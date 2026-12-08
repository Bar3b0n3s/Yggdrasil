#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Project/ProjectManager.h"
#include "EditorCore/Scripting/EditorScriptService.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/BuoyancyComponent.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Migrations.h"
#include "Engine/Scene/NavigationValidation.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubSceneValidation.h"
#include "Engine/Scene/WaterValidation.h"
#include "Support/EditorTestFixture.h"
#include "Support/ExpectLog.h"
#include "Support/TestData.h"
#include "Support/ValidatorTestTypes.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

// The sub-scene codes of project.validate (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3I;
// Scene/SubSceneValidation.h), in a file of their own: ProjectValidatorTests.cpp is at MSVC's section limit. Then an island
// validated against the worlds whose anchors name it (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 2).

namespace Engine {

	// Every diagnostic as "<file> <code> <entity> <component>.<field>: <message>", for failure messages.
	static std::string DescribeSubSceneDiagnostics(const ValidationReport& report)
	{
		std::string text;
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
			text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
		return text;
	}

	namespace {

		// The island of the ADR 0079 cases, and the worlds that name it.
		constexpr std::string_view IslandScenePath = "Assets/Scenes/Island.scene";
		constexpr std::string_view IslandWorldPath = "Assets/Scenes/World.scene";
		constexpr std::string_view IslandHarbourPath = "Assets/Scenes/Harbour.scene";
		// A scene file that does not parse, and a prefab that holds an anchor (the review's decision 1 and follow-up 2).
		constexpr std::string_view IslandBrokenPath = "Assets/Scenes/Broken.scene";
		constexpr std::string_view IslandPrefabPath = "Assets/Prefabs/Ferry.prefab";

		// One diagnostic's place: its entity, component and field.
		using IslandSite = std::tuple<std::string, std::string, std::string>;

		// A world scene on the editor's registry, not open (MakeIslandWorld), and its entity Viewer.
		struct IslandWorldScene
		{
			Scope<Scene> World{};
			UUID Viewer{};
		};

	}

	// The places of the diagnostics of `code` that `report` holds in the island's file.
	static std::set<IslandSite> FindIslandSites(const ValidationReport& report, std::string_view code)
	{
		std::set<IslandSite> sites;
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
		{
			if (diagnostic.Code == code && diagnostic.File == IslandScenePath)
				sites.emplace(diagnostic.Entity, diagnostic.Component, diagnostic.Field);
		}
		return sites;
	}

	// The codes among SCENE_NO_PRIMARY_CAMERA and AUDIO_NO_LISTENER that `report` holds in the island's file.
	static std::set<std::string> FindIslandViewerCodes(const ValidationReport& report)
	{
		std::set<std::string> codes;
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
		{
			if (diagnostic.File == IslandScenePath && (diagnostic.Code == SceneNoPrimaryCameraCode || diagnostic.Code == AudioNoListenerCode))
				codes.insert(diagnostic.Code);
		}
		return codes;
	}

	// A fresh project whose addressed open scene is the island Assets/Scenes/Island.scene, saved and registered; its handle.
	static AssetHandle OpenIslandScene(Test::EditorTestFixture& fixture)
	{
		fixture.CreateAndOpenProject();
		fixture.CreateAndOpenScene(IslandScenePath);
		EditorContext& editor = fixture.GetEditor();
		REQUIRE(editor.GetAssets().Refresh().has_value());
		const AssetHandle island = editor.GetAssets().Resolve(IslandScenePath).value_or(AssetHandle());
		REQUIRE(island.IsValid());
		return island;
	}

	// A world scene on the editor's registry, not open: an entity Viewer, with a primary Camera when `camera` and an
	// AudioListener when `listener`, and an anchor Landfall naming `island`.
	static IslandWorldScene MakeIslandWorld(EditorContext& editor, std::string name, AssetHandle island, bool camera, bool listener)
	{
		IslandWorldScene made;
		made.World = editor.CreateScene(std::move(name));
		const Entity viewer = made.World->CreateEntity("Viewer");
		made.Viewer = viewer.GetUUID();
		if (camera)
		{
			CameraComponent primary;
			primary.Primary = true;
			viewer.AddComponent<CameraComponent>(primary);
		}
		if (listener)
			viewer.AddComponent<AudioListenerComponent>();
		SubSceneComponent anchor{};
		anchor.Scene.SetHandle(island);
		made.World->CreateEntity("Landfall").AddComponent<SubSceneComponent>(anchor);
		return made;
	}

	// Writes the scene `world` to the project file `path`, which no tab holds, so validation reads it from the file.
	static void SaveIslandWorld(EditorContext& editor, const Scene& world, std::string_view path)
	{
		const Result<std::string> text = SceneSerializer::SaveToString(world);
		REQUIRE_MESSAGE(text.has_value(), (text ? "" : text.error().ToString()));
		const Result<VfsPath> file = VfsPath::Create("project", path);
		REQUIRE(file.has_value());
		REQUIRE(editor.WriteProjectFile(*file, std::as_bytes(std::span(text->data(), text->size()))).has_value());
	}

	// An empty scene Assets/Scenes/Other.scene, saved and registered: a scene a world can name instead of the island; its handle.
	static AssetHandle WriteOtherScene(EditorContext& editor)
	{
		const Scope<Scene> other = editor.CreateScene("Other");
		SaveIslandWorld(editor, *other, "Assets/Scenes/Other.scene");
		REQUIRE(editor.GetAssets().Refresh().has_value());
		const AssetHandle handle = editor.GetAssets().Resolve("Assets/Scenes/Other.scene").value_or(AssetHandle());
		REQUIRE(handle.IsValid());
		return handle;
	}

	// The open island gains an entity Speaker with a spatial AudioSource, which AUDIO_NO_LISTENER needs, and no camera.
	static void AddIslandSpeaker(EditorContext& editor)
	{
		SceneEdit edit(editor, "Speaker");
		AudioSourceComponent source;
		source.Spatial = true;
		editor.GetScene().CreateEntity("Speaker").AddComponent<AudioSourceComponent>(source);
		REQUIRE(edit.Commit().has_value());
	}

	// The open island gains an entity `name` whose ValidatorTarget names `target`; its id.
	static UUID AddIslandReference(EditorContext& editor, std::string_view name, UUID target)
	{
		SceneEdit edit(editor, std::string(name));
		const Entity entity = editor.GetScene().CreateEntity(name);
		const Result<Json> reference = JsonReader::Parse(std::format(R"({{"Target":"{}"}})", target.ToString()));
		REQUIRE(reference.has_value());
		REQUIRE(ComponentAccess::AddComponent(entity, "ValidatorTarget", &*reference).has_value());
		REQUIRE(edit.Commit().has_value());
		return entity.GetUUID();
	}

	// The id the ValidatorTarget of the open scene's entity `entity` names.
	static UUID ReadIslandReference(EditorContext& editor, UUID entity)
	{
		return editor.GetScene().FindEntityByID(entity).GetComponent<Test::ValidatorTargetComponent>().Target;
	}

	// The diagnostics of `code` that `report` holds in the island's file.
	static std::vector<ProjectDiagnostic> FindIslandDiagnostics(const ValidationReport& report, std::string_view code)
	{
		std::vector<ProjectDiagnostic> found;
		for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
		{
			if (diagnostic.Code == code && diagnostic.File == IslandScenePath)
				found.push_back(diagnostic);
		}
		return found;
	}

	// Validates with `scope`, failing the case on an error, the report described for failure messages.
	static ValidationReport ValidateIsland(EditorContext& editor, ValidationScope scope)
	{
		Result<ValidationReport> report = ProjectValidator::Validate(editor, scope);
		REQUIRE_MESSAGE(report.has_value(), (report ? "" : report.error().ToString()));
		return std::move(*report);
	}

	// Breaks the JSON of the project file `path` with a comma before its last brace, keeping every other byte: a world that does
	// not parse, whose text still holds the anchors' handles.
	static void BreakIslandFile(EditorContext& editor, std::string_view path)
	{
		const Result<VfsPath> file = VfsPath::Create("project", path);
		REQUIRE(file.has_value());
		Result<std::string> text = editor.GetVfs().ReadText(*file);
		REQUIRE(text.has_value());
		const size_t brace = text->rfind('}');
		REQUIRE(brace != std::string::npos);
		text->insert(brace, ",");
		REQUIRE(editor.WriteProjectFile(*file, std::as_bytes(std::span(text->data(), text->size()))).has_value());
	}

	// Writes the byte 0xFF, never valid UTF-8, before the last brace of the project file `path`, keeping every other byte: a
	// file whose text cannot be read, which may name any scene.
	static void CorruptIslandFile(EditorContext& editor, std::string_view path)
	{
		const Result<VfsPath> file = VfsPath::Create("project", path);
		REQUIRE(file.has_value());
		Result<std::string> text = editor.GetVfs().ReadText(*file);
		REQUIRE(text.has_value());
		const size_t brace = text->rfind('}');
		REQUIRE(brace != std::string::npos);
		text->insert(brace, 1, static_cast<char>(0xFF));
		REQUIRE(editor.WriteProjectFile(*file, std::as_bytes(std::span(text->data(), text->size()))).has_value());
	}

	// Writes the scene `world` to the project file `path` as a document that parses but does not load: its "Version" is one
	// above the current entity-document format's, which the load refuses.
	static void SaveNewerIslandWorld(EditorContext& editor, const Scene& world, std::string_view path)
	{
		const Result<std::string> text = SceneSerializer::SaveToString(world);
		REQUIRE_MESSAGE(text.has_value(), (text ? "" : text.error().ToString()));
		Result<Json> document = JsonReader::Parse(*text);
		REQUIRE(document.has_value());
		(*document)["Version"] = Migrations::CurrentVersion + 1;
		const std::string newer = document->dump(1, '\t');
		const Result<VfsPath> file = VfsPath::Create("project", path);
		REQUIRE(file.has_value());
		REQUIRE(editor.WriteProjectFile(*file, std::as_bytes(std::span(newer.data(), newer.size()))).has_value());
	}

	// How many ASSET_IMPORT_FAILED diagnostics `report` holds in the file `path`.
	static size_t CountImportFailures(const ValidationReport& report, std::string_view path)
	{
		return static_cast<size_t>(std::ranges::count_if(report.Diagnostics, [path](const ProjectDiagnostic& diagnostic)
		{
			return diagnostic.Code == AssetImportFailedCode && diagnostic.File == path;
		}));
	}

	// The island's PHYSICS_BUOYANCY_INVALID findings on Buoyancy.Water in `report`, each checked unfixable and naming `named`.
	static size_t CountIslandWaterFindings(const ValidationReport& report, std::string_view named)
	{
		size_t found = 0;
		for (const ProjectDiagnostic& diagnostic : FindIslandDiagnostics(report, PhysicsBuoyancyInvalidCode))
		{
			if (diagnostic.Component != "Buoyancy" || diagnostic.Field != "Water")
				continue;
			++found;
			CHECK_FALSE(diagnostic.AutoFixable);
			CHECK(diagnostic.Message.contains(named));
		}
		return found;
	}

	// The open island gains an entity Crew whose ValidatorCrew names `crew` under the one key "Deck", so its references share
	// one diagnostic subject; its id.
	static UUID AddIslandCrew(EditorContext& editor, const std::vector<UUID>& crew)
	{
		SceneEdit edit(editor, "Crew");
		const Entity entity = editor.GetScene().CreateEntity("Crew");
		Test::ValidatorCrewComponent component;
		component.Crews.emplace("Deck", crew);
		entity.AddComponent<Test::ValidatorCrewComponent>(component);
		REQUIRE(edit.Commit().has_value());
		return entity.GetUUID();
	}

	// The ids the ValidatorCrew of the open scene's entity `entity` names under "Deck".
	static std::vector<UUID> ReadIslandCrew(EditorContext& editor, UUID entity)
	{
		const std::map<std::string, std::vector<UUID>>& crews = editor.GetScene().FindEntityByID(entity).GetComponent<Test::ValidatorCrewComponent>().Crews;
		const auto deck = crews.find("Deck");
		return deck == crews.end() ? std::vector<UUID>() : deck->second;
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

		// ADR 0079 decision 1 item 2 (Skerries' S06): a placement keeps an island's references out of it, so one that names an
		// entity of the world that places the island resolves there. Validation reads the world as it reads every scene, here
		// its file, both with the scene scope and with the project scope: the Follower's component and script field naming the
		// world's Viewer are not dangling, and the fix clears only the Stray's reference, which names an entity of neither
		// scene, and the Crew's missing member, whose list under "Deck" also names the Viewer: the fix walk's guard keeps that
		// one (the p11s-validate review's finding 3; without the guard the subject "Deck" matches both). The worlds are read
		// again at each validation: the world saved without its Viewer leaves the Follower's and the Crew's references to it
		// dangling, and fixable.
		TEST_CASE("ProjectValidator: an island's reference to an entity of a world that names it is not dangling, and the fix leaves it")
		{
			Test::EditorTestFixture fixture("ValidatorIslandReferences", {}, &Test::RegisterValidatorTestTypes);
			const AssetHandle island = OpenIslandScene(fixture);
			EditorContext& editor = fixture.GetEditor();
			IslandWorldScene world = MakeIslandWorld(editor, "World", island, true, true);
			SaveIslandWorld(editor, *world.World, IslandWorldPath);

			const Result<VfsPath> script = VfsPath::Create("project", "Assets/Scripts/Follow.luau");
			REQUIRE(script.has_value());
			REQUIRE(editor.GetScriptService() != nullptr);
			const Result<EditorScriptWriteResult> written =
				editor.GetScriptService()->Write(*script, R"(return Script.Define("Follow", {Fields = {Target = Field.Entity()}}))");
			REQUIRE_MESSAGE(written.has_value(), (written ? "" : written.error().ToString()));
			const UUID follower = AddIslandReference(editor, "Follower", world.Viewer);
			{
				SceneEdit edit(editor, "Follow script");
				ScriptSlot slot;
				slot.Script = TypedAssetHandle<AssetType::Script>(written->Script);
				slot.Fields = { { "Target", VariantValue(Json(world.Viewer.ToString())) } };
				editor.GetScene().FindEntityByID(follower).AddComponent<ScriptComponent>(ScriptComponent{ { std::move(slot) } });
				REQUIRE(edit.Commit().has_value());
			}
			const UUID missing(0xffffffffffffff01ull);
			const UUID stray = AddIslandReference(editor, "Stray", missing);
			const UUID crew = AddIslandCrew(editor, { missing, world.Viewer });

			const IslandSite strayTarget{ stray.ToString(), "ValidatorTarget", "Target" };
			const IslandSite crewDeck{ crew.ToString(), "ValidatorCrew", "Crews" };
			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
			{
				const ValidationReport report = ValidateIsland(editor, scope);
				INFO(DescribeSubSceneDiagnostics(report));
				CHECK(FindIslandSites(report, EntityDanglingReferenceCode) == std::set<IslandSite>{ strayTarget, crewDeck });
			}

			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Project, FixSelection{ .All = true });
			REQUIRE_MESSAGE(fixed.has_value(), (fixed ? "" : fixed.error().ToString()));
			CHECK(FindIslandSites(fixed->After, EntityDanglingReferenceCode).empty());
			CHECK_FALSE(ReadIslandReference(editor, stray).IsValid());
			CHECK(ReadIslandReference(editor, follower) == world.Viewer);
			CHECK(ReadIslandCrew(editor, crew) == std::vector<UUID>{ UUID(), world.Viewer });
			const ScriptComponent& scripts = editor.GetScene().FindEntityByID(follower).GetComponent<ScriptComponent>();
			REQUIRE(scripts.Scripts.size() == 1);
			const auto target = scripts.Scripts.front().Fields.find("Target");
			REQUIRE(target != scripts.Scripts.front().Fields.end());
			CHECK(target->second.Get() == Json(world.Viewer.ToString()));

			world.World->DestroyEntity(world.World->FindEntityByID(world.Viewer));
			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			const Result<ValidationReport> without = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(without.has_value(), (without ? "" : without.error().ToString()));
			INFO(DescribeSubSceneDiagnostics(*without));
			CHECK(FindIslandSites(*without, EntityDanglingReferenceCode)
				== std::set<IslandSite>{ { follower.ToString(), "Script", "Scripts[0].Fields.Target" }, { follower.ToString(), "ValidatorTarget", "Target" }, crewDeck });
			for (const ProjectDiagnostic& diagnostic : without->Diagnostics)
			{
				if (diagnostic.Code == EntityDanglingReferenceCode)
				{
					CHECK(diagnostic.AutoFixable);
					CHECK(diagnostic.Message.contains(IslandWorldPath));
				}
			}
		}

		// ADR 0079 decision 1 item 2: two worlds name the island and only one holds the entity its Follower names. The reference
		// dangles where the other places the island, so it is reported, naming that world, but never fixable: clearing it would
		// break it in the world that holds the entity. Harbour saved naming another scene leaves World the island's only world,
		// so the reference resolves; an open scene never saved whose anchor names the island is a world too, and lacking the
		// Viewer it brings the report back.
		TEST_CASE("ProjectValidator: an island's reference that another world naming it lacks is reported, and the fix leaves it")
		{
			Test::EditorTestFixture fixture("ValidatorIslandPartialReference", {}, &Test::RegisterValidatorTestTypes);
			const AssetHandle island = OpenIslandScene(fixture);
			EditorContext& editor = fixture.GetEditor();
			const IslandWorldScene world = MakeIslandWorld(editor, "World", island, true, true);
			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			const IslandWorldScene harbour = MakeIslandWorld(editor, "Harbour", island, true, true);
			SaveIslandWorld(editor, *harbour.World, IslandHarbourPath);
			const UUID follower = AddIslandReference(editor, "Follower", world.Viewer);

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), (report ? "" : report.error().ToString()));
			INFO(DescribeSubSceneDiagnostics(*report));
			CHECK(FindIslandSites(*report, EntityDanglingReferenceCode) == std::set<IslandSite>{ { follower.ToString(), "ValidatorTarget", "Target" } });
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == EntityDanglingReferenceCode)
				{
					CHECK_FALSE(diagnostic.AutoFixable);
					CHECK(diagnostic.Message.contains(IslandHarbourPath));
				}
			}

			const Result<FixReport> fixed =
				ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = false, .IdsOrCodes = { std::string(EntityDanglingReferenceCode) } });
			REQUIRE_MESSAGE(fixed.has_value(), (fixed ? "" : fixed.error().ToString()));
			CHECK(fixed->Fixed.empty());
			CHECK(ReadIslandReference(editor, follower) == world.Viewer);

			// Validates the island with the project scope: the places of its dangling references, each checked unfixable.
			const auto findDangling = [&editor]()
			{
				const Result<ValidationReport> after = ProjectValidator::Validate(editor, ValidationScope::Project);
				REQUIRE_MESSAGE(after.has_value(), (after ? "" : after.error().ToString()));
				INFO(DescribeSubSceneDiagnostics(*after));
				for (const ProjectDiagnostic& diagnostic : after->Diagnostics)
				{
					if (diagnostic.Code == EntityDanglingReferenceCode && diagnostic.File == IslandScenePath)
						CHECK_FALSE(diagnostic.AutoFixable);
				}
				return FindIslandSites(*after, EntityDanglingReferenceCode);
			};
			const IslandWorldScene moved = MakeIslandWorld(editor, "Harbour", WriteOtherScene(editor), true, true);
			SaveIslandWorld(editor, *moved.World, IslandHarbourPath);
			CHECK(findDangling().empty());

			const OpenSceneId islandId = editor.GetActiveSceneId();
			IslandWorldScene pier = MakeIslandWorld(editor, "Pier", island, true, true);
			const Result<OpenSceneId> pierId = editor.AddScene(std::move(pier.World), std::nullopt, true);
			REQUIRE_MESSAGE(pierId.has_value(), (pierId ? "" : pierId.error().ToString()));
			REQUIRE(editor.ActivateScene(islandId).has_value());
			CHECK(findDangling() == std::set<IslandSite>{ { follower.ToString(), "ValidatorTarget", "Target" } });
		}

		// ADR 0079 decision 1 item 2: an island renders through the primary camera of the world that places it (its own Primary is
		// placed false) and is heard from that world's listener, or its primary camera (§10.2). World, a file, has a Viewer with
		// both; Harbour, open with only unsaved edits, has a primary camera. With both naming the island, its Speaker and its
		// EditCam, a camera that is not Primary, report neither code, with either scope. Each code then follows the worlds as
		// they are at each validation: Harbour's Viewer trading its camera for an AudioListener brings back only
		// SCENE_NO_PRIMARY_CAMERA, naming Harbour and never fixable, though the island has one camera (the p11s-validate
		// review's finding 4: a placement demotes the island's own); without the listener too, AUDIO_NO_LISTENER as well,
		// naming Harbour.
		TEST_CASE("ProjectValidator: an island whose worlds have a primary camera and a listener reports neither code")
		{
			Test::EditorTestFixture fixture("ValidatorIslandViewers");
			const AssetHandle island = OpenIslandScene(fixture);
			EditorContext& editor = fixture.GetEditor();
			AddIslandSpeaker(editor);
			{
				SceneEdit edit(editor, "EditCam");
				editor.GetScene().CreateEntity("EditCam").AddComponent<CameraComponent>();
				REQUIRE(edit.Commit().has_value());
			}
			const IslandWorldScene world = MakeIslandWorld(editor, "World", island, true, true);
			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			const OpenSceneId islandId = editor.GetActiveSceneId();
			IslandWorldScene harbour = MakeIslandWorld(editor, "Harbour", island, true, false);
			const Result<VfsPath> harbourPath = VfsPath::Create("project", IslandHarbourPath);
			REQUIRE(harbourPath.has_value());
			const Result<OpenSceneId> harbourId = editor.AddScene(std::move(harbour.World), *harbourPath, true);
			REQUIRE_MESSAGE(harbourId.has_value(), (harbourId ? "" : harbourId.error().ToString()));
			REQUIRE(editor.ActivateScene(islandId).has_value());

			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
			{
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, scope);
				REQUIRE_MESSAGE(report.has_value(), (report ? "" : report.error().ToString()));
				INFO(DescribeSubSceneDiagnostics(*report));
				CHECK(FindIslandViewerCodes(*report).empty());
			}

			// Edits Harbour's Viewer through `change`, then validates the island with the scene scope: the viewer codes it reports,
			// each checked to name Harbour and to be unfixable.
			const auto editHarbour = [&editor, &harbourId, islandId, viewer = harbour.Viewer](auto change)
			{
				REQUIRE(editor.ActivateScene(*harbourId).has_value());
				{
					SceneEdit edit(editor, "Viewer");
					change(editor.GetScene().FindEntityByID(viewer));
					REQUIRE(edit.Commit().has_value());
				}
				REQUIRE(editor.ActivateScene(islandId).has_value());
				const ValidationReport report = ValidateIsland(editor, ValidationScope::Scene);
				INFO(DescribeSubSceneDiagnostics(report));
				for (const std::string_view code : { SceneNoPrimaryCameraCode, AudioNoListenerCode })
				{
					for (const ProjectDiagnostic& diagnostic : FindIslandDiagnostics(report, code))
					{
						CHECK_FALSE(diagnostic.AutoFixable);
						CHECK(diagnostic.Message.contains(IslandHarbourPath));
						CHECK_FALSE(diagnostic.Message.contains(IslandWorldPath));
					}
				}
				return FindIslandViewerCodes(report);
			};
			CHECK(editHarbour([](Entity viewer)
			{
				viewer.RemoveComponent<CameraComponent>();
				viewer.AddComponent<AudioListenerComponent>();
			}) == std::set<std::string>{ std::string(SceneNoPrimaryCameraCode) });
			CHECK(editHarbour([](Entity viewer)
			{
				viewer.RemoveComponent<AudioListenerComponent>();
			}) == std::set<std::string>{ std::string(SceneNoPrimaryCameraCode), std::string(AudioNoListenerCode) });
			// The fix leaves the island's EditCam as it is: making it Primary would not give Harbour a view.
			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = true });
			REQUIRE_MESSAGE(fixed.has_value(), (fixed ? "" : fixed.error().ToString()));
			CHECK_FALSE(editor.GetScene().FindEntityByPath("/EditCam").GetComponent<CameraComponent>().Primary);
		}

		// ADR 0079 decision 1 item 2, the kept case: a scene that no world's anchor names is validated as a scene on its own. World
		// has a primary camera and a listener, but its anchor names another scene, so the island's Speaker reports both codes and
		// its Follower's reference to World's Viewer dangles, with either scope.
		TEST_CASE("ProjectValidator: a scene that no world names reports SCENE_NO_PRIMARY_CAMERA and AUDIO_NO_LISTENER")
		{
			Test::EditorTestFixture fixture("ValidatorIslandUnnamed", {}, &Test::RegisterValidatorTestTypes);
			static_cast<void>(OpenIslandScene(fixture));
			EditorContext& editor = fixture.GetEditor();
			AddIslandSpeaker(editor);
			const IslandWorldScene world = MakeIslandWorld(editor, "World", WriteOtherScene(editor), true, true);
			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			const UUID follower = AddIslandReference(editor, "Follower", world.Viewer);

			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
			{
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, scope);
				REQUIRE_MESSAGE(report.has_value(), (report ? "" : report.error().ToString()));
				INFO(DescribeSubSceneDiagnostics(*report));
				CHECK(FindIslandViewerCodes(*report) == std::set<std::string>{ std::string(SceneNoPrimaryCameraCode), std::string(AudioNoListenerCode) });
				CHECK(FindIslandSites(*report, EntityDanglingReferenceCode) == std::set<IslandSite>{ { follower.ToString(), "ValidatorTarget", "Target" } });
			}
		}

		// The p11s-validate review's finding 2: an island checked from its file, with no tab holding it, and from a tab that is
		// not the addressed scene, the two paths Skerries' 242 warnings came from (S06: islands on disk, a project-scope
		// project_validate, the world open). The island, saved with its Follower naming World's Viewer and its Stray naming no
		// entity, is replaced in its tab by an empty scene: the project scope reads it from its file and reports only the
		// Stray's reference, not fixable there. Opened again in a tab of its own while the empty scene stays addressed, it
		// reports the same.
		TEST_CASE("ProjectValidator: an island read from its file or from another tab is validated against its worlds")
		{
			Test::EditorTestFixture fixture("ValidatorIslandScopes", {}, &Test::RegisterValidatorTestTypes);
			const AssetHandle island = OpenIslandScene(fixture);
			EditorContext& editor = fixture.GetEditor();
			const IslandWorldScene world = MakeIslandWorld(editor, "World", island, true, true);
			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			const UUID follower = AddIslandReference(editor, "Follower", world.Viewer);
			const UUID stray = AddIslandReference(editor, "Stray", UUID(0xffffffffffffff01ull));
			SaveIslandWorld(editor, editor.GetScene(), IslandScenePath);

			// The island's dangling references with the project scope, each checked unfixable.
			const auto findDangling = [&editor]()
			{
				const ValidationReport report = ValidateIsland(editor, ValidationScope::Project);
				INFO(DescribeSubSceneDiagnostics(report));
				for (const ProjectDiagnostic& diagnostic : FindIslandDiagnostics(report, EntityDanglingReferenceCode))
					CHECK_FALSE(diagnostic.AutoFixable);
				return FindIslandSites(report, EntityDanglingReferenceCode);
			};
			const std::set<IslandSite> strayOnly{ { stray.ToString(), "ValidatorTarget", "Target" } };
			const Result<VfsPath> islandPath = VfsPath::Create("project", IslandScenePath);
			const Result<VfsPath> otherPath = VfsPath::Create("project", "Assets/Scenes/Other.scene");
			REQUIRE(islandPath.has_value());
			REQUIRE(otherPath.has_value());
			editor.SetScene(editor.CreateScene("Other"), *otherPath, true);
			REQUIRE(editor.FindOpenScene(*islandPath) == NoOpenScene);
			CHECK(findDangling() == strayOnly);

			const OpenSceneId otherId = editor.GetActiveSceneId();
			Scope<Scene> reopened = editor.CreateScene("Island");
			LoadReport report;
			const Status loaded = SceneSerializer::LoadFromFile(*reopened, editor.GetVfs(), *islandPath, LoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), (loaded ? "" : loaded.error().ToString()));
			REQUIRE(reopened->FindEntityByID(follower).IsValid());
			REQUIRE(editor.AddScene(std::move(reopened), *islandPath).has_value());
			REQUIRE(editor.ActivateScene(otherId).has_value());
			CHECK(findDangling() == strayOnly);
		}

		// The p11s-validate review's finding 1 and the lead's decision 1: a file that cannot be read never makes an island read as
		// unnamed. Broken.scene's text names a SubScene but does not parse: while it cannot be read, the fix clears no island's
		// unresolved reference, so the island's Stray, which names no entity, is reported unfixable, naming Broken.scene, which is
		// reported in its own right, once, with either scope. Then World, the island's one world, is broken too, its text still
		// holding the island's handle: World is an unreadable world of the island, so the Follower's reference to World's Viewer
		// is reported unfixable, naming World, and the fix leaves both references. The recheck's R2 adds the other two kinds:
		// World written as a document that parses, names the island and does not load (a newer Version) is a world of the
		// island all the same; and, World restored, Broken.scene's bytes made invalid UTF-8 make it a world of every scene, so
		// the Stray is reported as before, Broken.scene reported once, and a scene that no anchor names, Lone, open in a tab of
		// its own, keeps its Drifter's reference unfixable and its SCENE_NO_PRIMARY_CAMERA, both naming Broken.scene.
		TEST_CASE("ProjectValidator: an island's reference to a world that cannot be read is reported and the fix leaves it")
		{
			Test::EditorTestFixture fixture("ValidatorIslandUnreadable", {}, &Test::RegisterValidatorTestTypes);
			const AssetHandle island = OpenIslandScene(fixture);
			EditorContext& editor = fixture.GetEditor();
			const IslandWorldScene world = MakeIslandWorld(editor, "World", island, true, true);
			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			const UUID follower = AddIslandReference(editor, "Follower", world.Viewer);
			const UUID missing(0xffffffffffffff01ull);
			const UUID stray = AddIslandReference(editor, "Stray", missing);
			const IslandWorldScene broken = MakeIslandWorld(editor, "Broken", WriteOtherScene(editor), true, true);
			SaveIslandWorld(editor, *broken.World, IslandBrokenPath);
			BreakIslandFile(editor, IslandBrokenPath);

			// Validates with `scope`: the island's dangling references, each checked unfixable and naming `named`; Broken.scene's
			// ASSET_IMPORT_FAILED checked reported once.
			const auto findDangling = [&editor](ValidationScope scope, std::string_view named)
			{
				const ValidationReport report = ValidateIsland(editor, scope);
				INFO(DescribeSubSceneDiagnostics(report));
				for (const ProjectDiagnostic& diagnostic : FindIslandDiagnostics(report, EntityDanglingReferenceCode))
				{
					CHECK_FALSE(diagnostic.AutoFixable);
					CHECK(diagnostic.Message.contains(named));
				}
				CHECK(CountImportFailures(report, IslandBrokenPath) == 1);
				return FindIslandSites(report, EntityDanglingReferenceCode);
			};
			const IslandSite strayTarget{ stray.ToString(), "ValidatorTarget", "Target" };
			const IslandSite followerTarget{ follower.ToString(), "ValidatorTarget", "Target" };
			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
				CHECK(findDangling(scope, IslandBrokenPath) == std::set<IslandSite>{ strayTarget });

			// World is a registered scene asset, so the editor's import of the changed file reports it too.
			const Test::ExpectLog worldImport(LogLevel::Error, IslandWorldPath);
			BreakIslandFile(editor, IslandWorldPath);
			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
				CHECK(findDangling(scope, IslandWorldPath) == std::set<IslandSite>{ strayTarget, followerTarget });
			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = true });
			REQUIRE_MESSAGE(fixed.has_value(), (fixed ? "" : fixed.error().ToString()));
			CHECK(ReadIslandReference(editor, follower) == world.Viewer);
			CHECK(ReadIslandReference(editor, stray) == missing);

			SaveNewerIslandWorld(editor, *world.World, IslandWorldPath);
			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
				CHECK(findDangling(scope, IslandWorldPath) == std::set<IslandSite>{ strayTarget, followerTarget });

			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			CorruptIslandFile(editor, IslandBrokenPath);
			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
				CHECK(findDangling(scope, IslandBrokenPath) == std::set<IslandSite>{ strayTarget });

			const Result<VfsPath> lonePath = VfsPath::Create("project", "Assets/Scenes/Lone.scene");
			REQUIRE(lonePath.has_value());
			const Result<OpenSceneId> loneId = editor.AddScene(editor.CreateScene("Lone"), *lonePath, true);
			REQUIRE_MESSAGE(loneId.has_value(), (loneId ? "" : loneId.error().ToString()));
			REQUIRE(editor.GetActiveSceneId() == *loneId);
			const UUID drifter = AddIslandReference(editor, "Drifter", missing);
			const ValidationReport lone = ValidateIsland(editor, ValidationScope::Scene);
			INFO(DescribeSubSceneDiagnostics(lone));
			std::set<std::string> loneCodes;
			for (const ProjectDiagnostic& diagnostic : lone.Diagnostics)
			{
				if (diagnostic.File != lonePath->GetPath() || (diagnostic.Code != EntityDanglingReferenceCode && diagnostic.Code != SceneNoPrimaryCameraCode))
					continue;
				loneCodes.insert(diagnostic.Code);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Message.contains(IslandBrokenPath));
				if (diagnostic.Code == EntityDanglingReferenceCode)
					CHECK(diagnostic.Entity == drifter.ToString());
			}
			CHECK(loneCodes == std::set<std::string>{ std::string(EntityDanglingReferenceCode), std::string(SceneNoPrimaryCameraCode) });
		}

		// The p11s-validate review's follow-up 2: a prefab asset that holds a SubScene anchor is a world of the island it names,
		// which a session may place in any scene, so its entities are not known. World, a scene file, names the island and
		// holds the Viewer the Follower names, so that reference resolves; the Stray's, which no known world holds, is reported
		// and never fixable while the prefab names the island, naming the prefab. By the recheck's R1, a world that is not
		// known neither meets nor lacks what the island needs: World has a primary camera and a listener, so the island, with
		// its Speaker and no camera, reports neither SCENE_NO_PRIMARY_CAMERA nor AUDIO_NO_LISTENER. R2: Ferry.prefab given
		// JSON that does not parse is a world of the island all the same, reported once as ASSET_IMPORT_FAILED, and the Stray
		// stays unfixable, naming it.
		TEST_CASE("ProjectValidator: an island that a prefab's anchor names keeps its unresolved references unfixable")
		{
			Test::EditorTestFixture fixture("ValidatorIslandPrefab", {}, &Test::RegisterValidatorTestTypes);
			const AssetHandle island = OpenIslandScene(fixture);
			EditorContext& editor = fixture.GetEditor();
			AddIslandSpeaker(editor);
			const IslandWorldScene world = MakeIslandWorld(editor, "World", island, true, true);
			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			const UUID follower = AddIslandReference(editor, "Follower", world.Viewer);
			const UUID missing(0xffffffffffffff01ull);
			const UUID stray = AddIslandReference(editor, "Stray", missing);
			const std::string prefab = std::format(R"({{
	"Format": "Prefab",
	"Version": 1,
	"Name": "Ferry",
	"Root": "e000000000000301",
	"ComponentVersions": {{
		"Transform": 1,
		"SubScene": 1
	}},
	"Entities": [
		{{
			"ID": "e000000000000301",
			"Name": "Ferry",
			"Parent": null,
			"Active": true,
			"Tags": [],
			"Components": {{
				"Transform": {{
					"Translation": [0, 0, 0],
					"Rotation": [0, 0, 0, 1],
					"Scale": [1, 1, 1]
				}},
				"SubScene": {{
					"Scene": "{}"
				}}
			}}
		}}
	]
}}
)",
				island.ToString());
			const Result<VfsPath> prefabFile = VfsPath::Create("project", IslandPrefabPath);
			REQUIRE(prefabFile.has_value());
			REQUIRE(editor.WriteProjectFile(*prefabFile, std::as_bytes(std::span(prefab.data(), prefab.size()))).has_value());

			// Validates with both scopes: the island reports only the Stray's reference, unfixable and naming the prefab, and
			// neither viewer code; with `broken`, the prefab's ASSET_IMPORT_FAILED once.
			const auto validate = [&editor, stray](bool broken)
			{
				for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
				{
					const ValidationReport report = ValidateIsland(editor, scope);
					INFO(DescribeSubSceneDiagnostics(report));
					CHECK(FindIslandSites(report, EntityDanglingReferenceCode) == std::set<IslandSite>{ { stray.ToString(), "ValidatorTarget", "Target" } });
					for (const ProjectDiagnostic& diagnostic : FindIslandDiagnostics(report, EntityDanglingReferenceCode))
					{
						CHECK_FALSE(diagnostic.AutoFixable);
						CHECK(diagnostic.Message.contains(IslandPrefabPath));
					}
					CHECK(FindIslandViewerCodes(report).empty());
					CHECK(CountImportFailures(report, IslandPrefabPath) == (broken ? 1u : 0u));
				}
			};
			validate(false);
			const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = true });
			REQUIRE_MESSAGE(fixed.has_value(), (fixed ? "" : fixed.error().ToString()));
			CHECK(ReadIslandReference(editor, stray) == missing);
			CHECK(ReadIslandReference(editor, follower) == world.Viewer);

			BreakIslandFile(editor, IslandPrefabPath);
			validate(true);
			const Result<FixReport> refixed = ProjectValidator::Fix(editor, ValidationScope::Project, FixSelection{ .All = true });
			REQUIRE_MESSAGE(refixed.has_value(), (refixed ? "" : refixed.error().ToString()));
			CHECK(ReadIslandReference(editor, stray) == missing);
		}

		// The p11s-validate review's follow-up 1: an island's Buoyancy whose Water names a water of the world that places it floats
		// there, so PHYSICS_BUOYANCY_INVALID resolves its Water against the worlds that name the island, by the references' rule.
		// The Boat's Water is World's Sea: valid, with either scope. Harbour, which names the island and has no Sea, brings the
		// report back, naming Harbour, never fixable. Harbour broken, unreadable, is a world that is not known, which neither
		// holds nor lacks the Sea (the recheck's R1): World, the one known world, floats the Boat, so the report goes, and
		// Harbour is reported once as ASSET_IMPORT_FAILED.
		TEST_CASE("ProjectValidator: an island's Buoyancy whose Water is a water of every known world that names it is valid")
		{
			Test::EditorTestFixture fixture("ValidatorIslandBuoyancy");
			const AssetHandle island = OpenIslandScene(fixture);
			EditorContext& editor = fixture.GetEditor();
			IslandWorldScene world = MakeIslandWorld(editor, "World", island, true, true);
			const Entity seaEntity = world.World->CreateEntity("Sea");
			seaEntity.AddComponent<WaterComponent>();
			const UUID sea = seaEntity.GetUUID();
			SaveIslandWorld(editor, *world.World, IslandWorldPath);
			{
				SceneEdit edit(editor, "Boat");
				const Entity boat = editor.GetScene().CreateEntity("Boat");
				boat.AddComponent<RigidBodyComponent>();
				boat.AddComponent<BoxColliderComponent>();
				BuoyancyComponent buoyancy;
				buoyancy.Water = sea;
				boat.AddComponent<BuoyancyComponent>(buoyancy);
				REQUIRE(edit.Commit().has_value());
			}

			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
			{
				const ValidationReport report = ValidateIsland(editor, scope);
				INFO(DescribeSubSceneDiagnostics(report));
				CHECK(CountIslandWaterFindings(report, "") == 0);
			}
			const IslandWorldScene harbour = MakeIslandWorld(editor, "Harbour", island, true, true);
			SaveIslandWorld(editor, *harbour.World, IslandHarbourPath);
			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
			{
				const ValidationReport report = ValidateIsland(editor, scope);
				INFO(DescribeSubSceneDiagnostics(report));
				CHECK(CountIslandWaterFindings(report, IslandHarbourPath) == 1);
			}
			BreakIslandFile(editor, IslandHarbourPath);
			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
			{
				const ValidationReport report = ValidateIsland(editor, scope);
				INFO(DescribeSubSceneDiagnostics(report));
				CHECK(CountIslandWaterFindings(report, "") == 0);
				CHECK(CountImportFailures(report, IslandHarbourPath) == 1);
			}
		}

		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3G): one NAV_AGENT_INVALID finding an agent, the first of its
		// causes, on its field; an agent the phase moves as it says reports nothing, nor does a disabled one. An island checks its
		// agents against the worlds that name it (ADR 0079 decision 1 item 2), by FindLackingWorlds' rule, with no finding for
		// its own missing Navigation. The case lives here beside the island helpers; the code's place in the tables is
		// ProjectValidatorTests.cpp's.
		TEST_CASE("ProjectValidator: NAV_AGENT_INVALID reports a misconfigured agent, and an island's agents against the worlds that name it")
		{
			// The (component, field) of each NAV_AGENT_INVALID finding by its entity's id, in the file `file`.
			const auto findAgents = [](const ValidationReport& report, std::string_view file)
			{
				std::map<std::string, std::pair<std::string, std::string>> found;
				for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				{
					if (diagnostic.Code == NavAgentInvalidCode && diagnostic.File == file)
					{
						CHECK_FALSE(diagnostic.AutoFixable);
						CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
						found.emplace(diagnostic.Entity, std::pair(diagnostic.Component, diagnostic.Field));
					}
				}
				return found;
			};
			const auto addAgent = [](Scene& scene, std::string_view name, NavAgentComponent agent)
			{
				Entity entity = scene.CreateEntity(name);
				entity.AddComponent<NavAgentComponent>(std::move(agent));
				return entity;
			};

			SUBCASE("a scene's agents")
			{
				Test::EditorTestFixture fixture("ValidatorNavAgent");
				fixture.CreateAndOpenProject();
				fixture.CreateAndOpenScene("Assets/Scenes/Beach.scene");
				EditorContext& editor = fixture.GetEditor();
				constexpr std::string_view File = "Assets/Scenes/Beach.scene";
				UUID crab;
				{
					SceneEdit edit(editor, "Agents");
					crab = addAgent(editor.GetScene(), "Crab", NavAgentComponent{}).GetUUID();
					static_cast<void>(addAgent(editor.GetScene(), "Heron", NavAgentComponent{ .Move = NavAgentMove::Report }));
					REQUIRE(edit.Commit().has_value());
				}
				// Without a Navigation component the Engine agent stands; the Report agent is fine.
				const auto before = findAgents(ValidateIsland(editor, ValidationScope::Scene), File);
				REQUIRE(before.size() == 1);
				CHECK(before.at(crab.ToString()) == std::pair<std::string, std::string>("NavAgent", "Move"));

				UUID goat;
				UUID seated;
				UUID rider;
				UUID ball;
				UUID carrier;
				UUID disabled;
				{
					SceneEdit edit(editor, "Navigation");
					Scene& scene = editor.GetScene();
					NavigationComponent navigation;
					navigation.AgentTypes = { NavAgentType{ .Name = "Crab" }, NavAgentType{ .Name = "Goat" } };
					scene.CreateEntity("Navigation").AddComponent<NavigationComponent>(navigation);
					goat = addAgent(scene, "Goat", NavAgentComponent{ .AgentType = "Goats" }).GetUUID();
					seated = addAgent(scene, "Seated", NavAgentComponent{ .AgentType = "Goat", .Move = NavAgentMove::Character }).GetUUID();
					Entity riding = addAgent(scene, "Rider", NavAgentComponent{ .AgentType = "Goat" });
					riding.AddComponent<CharacterControllerComponent>();
					rider = riding.GetUUID();
					Entity rolling = addAgent(scene, "Ball", NavAgentComponent{});
					rolling.AddComponent<RigidBodyComponent>();
					rolling.AddComponent<BoxColliderComponent>();
					ball = rolling.GetUUID();
					Entity carrying = addAgent(scene, "Carrier", NavAgentComponent{ .AgentType = "Crab" });
					carrying.AddComponent<NavObstacleComponent>();
					carrier = carrying.GetUUID();
					// A Character agent with its controller, and a disabled misconfigured one: neither reports.
					Entity walker = addAgent(scene, "Walker", NavAgentComponent{ .Move = NavAgentMove::Character });
					walker.AddComponent<CharacterControllerComponent>();
					Entity off = addAgent(scene, "Off", NavAgentComponent{ .AgentType = "Nobody" });
					off.SetActive(false);
					disabled = off.GetUUID();
					REQUIRE(edit.Commit().has_value());
				}
				const ValidationReport report = ValidateIsland(editor, ValidationScope::Scene);
				INFO(DescribeSubSceneDiagnostics(report));
				const auto after = findAgents(report, File);
				CHECK(after.size() == 5);
				CHECK_FALSE(after.contains(crab.ToString()));
				CHECK(after.at(goat.ToString()) == std::pair<std::string, std::string>("NavAgent", "AgentType"));
				CHECK(after.at(seated.ToString()) == std::pair<std::string, std::string>("NavAgent", "Move"));
				CHECK(after.at(rider.ToString()) == std::pair<std::string, std::string>("NavAgent", "Move"));
				CHECK(after.at(ball.ToString()) == std::pair<std::string, std::string>("NavAgent", "Move"));
				CHECK(after.at(carrier.ToString()) == std::pair<std::string, std::string>("NavObstacle", ""));
				CHECK_FALSE(after.contains(disabled.ToString()));
				// The unknown agent type names the close one.
				for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				{
					if (diagnostic.Code == NavAgentInvalidCode && diagnostic.Entity == goat.ToString())
						CHECK(diagnostic.Message.contains("'Goat'"));
				}
			}

			SUBCASE("an island's agents against its worlds")
			{
				Test::EditorTestFixture fixture("ValidatorIslandNavAgent");
				const AssetHandle island = OpenIslandScene(fixture);
				EditorContext& editor = fixture.GetEditor();
				UUID goat;
				UUID seated;
				{
					SceneEdit edit(editor, "Agents");
					goat = addAgent(editor.GetScene(), "Goat", NavAgentComponent{ .AgentType = "Goat" }).GetUUID();
					seated = addAgent(editor.GetScene(), "Seated", NavAgentComponent{ .Move = NavAgentMove::Character }).GetUUID();
					REQUIRE(edit.Commit().has_value());
				}
				// A world without a Navigation component: the goat stands where it places the island; the seated one reports as
				// anywhere. The island's own missing Navigation is never reported.
				IslandWorldScene world = MakeIslandWorld(editor, "World", island, true, true);
				SaveIslandWorld(editor, *world.World, IslandWorldPath);
				for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
				{
					const ValidationReport report = ValidateIsland(editor, scope);
					INFO(DescribeSubSceneDiagnostics(report));
					const auto found = findAgents(report, IslandScenePath);
					REQUIRE(found.size() == 2);
					CHECK(found.at(goat.ToString()) == std::pair<std::string, std::string>("NavAgent", "Move"));
					CHECK(found.at(seated.ToString()) == std::pair<std::string, std::string>("NavAgent", "Move"));
					for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
					{
						if (diagnostic.Code == NavAgentInvalidCode && diagnostic.Entity == goat.ToString())
							CHECK(diagnostic.Message.contains(IslandWorldPath));
					}
				}
				// The world with a Navigation holding Goat: only the seated one.
				NavigationComponent navigation;
				navigation.AgentTypes = { NavAgentType{ .Name = "Goat" } };
				world.World->CreateEntity("Navigation").AddComponent<NavigationComponent>(navigation);
				SaveIslandWorld(editor, *world.World, IslandWorldPath);
				{
					const auto found = findAgents(ValidateIsland(editor, ValidationScope::Scene), IslandScenePath);
					CHECK(found.size() == 1);
					CHECK(found.contains(seated.ToString()));
				}
				// A second world whose Navigation holds only Crab: the goat's type is reported, naming Harbour.
				IslandWorldScene harbour = MakeIslandWorld(editor, "Harbour", island, true, true);
				NavigationComponent crabs;
				crabs.AgentTypes = { NavAgentType{ .Name = "Crab" } };
				harbour.World->CreateEntity("Navigation").AddComponent<NavigationComponent>(crabs);
				SaveIslandWorld(editor, *harbour.World, IslandHarbourPath);
				const ValidationReport report = ValidateIsland(editor, ValidationScope::Project);
				INFO(DescribeSubSceneDiagnostics(report));
				const auto found = findAgents(report, IslandScenePath);
				REQUIRE(found.size() == 2);
				CHECK(found.at(goat.ToString()) == std::pair<std::string, std::string>("NavAgent", "AgentType"));
				for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				{
					if (diagnostic.Code == NavAgentInvalidCode && diagnostic.Entity == goat.ToString())
					{
						CHECK(diagnostic.Message.contains(IslandHarbourPath));
						CHECK_FALSE(diagnostic.Message.contains(IslandWorldPath));
					}
				}
			}
		}
	}

}
