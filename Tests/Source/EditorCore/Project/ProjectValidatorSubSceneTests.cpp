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
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubSceneValidation.h"
#include "Support/EditorTestFixture.h"
#include "Support/TestData.h"
#include "Support/ValidatorTestTypes.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <format>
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
		// scene. The worlds are read again at each validation: the world saved without its Viewer leaves both of the
		// Follower's references dangling, and fixable.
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
			const UUID stray = AddIslandReference(editor, "Stray", UUID(0xffffffffffffff01ull));

			const IslandSite strayTarget{ stray.ToString(), "ValidatorTarget", "Target" };
			for (const ValidationScope scope : { ValidationScope::Scene, ValidationScope::Project })
			{
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, scope);
				REQUIRE_MESSAGE(report.has_value(), (report ? "" : report.error().ToString()));
				INFO(DescribeSubSceneDiagnostics(*report));
				CHECK(FindIslandSites(*report, EntityDanglingReferenceCode) == std::set<IslandSite>{ strayTarget });
			}

			const Result<FixReport> fixed =
				ProjectValidator::Fix(editor, ValidationScope::Project, FixSelection{ .All = false, .IdsOrCodes = { std::string(EntityDanglingReferenceCode) } });
			REQUIRE_MESSAGE(fixed.has_value(), (fixed ? "" : fixed.error().ToString()));
			CHECK(fixed->Fixed.size() == 1);
			CHECK(FindIslandSites(fixed->After, EntityDanglingReferenceCode).empty());
			CHECK_FALSE(ReadIslandReference(editor, stray).IsValid());
			CHECK(ReadIslandReference(editor, follower) == world.Viewer);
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
				== std::set<IslandSite>{ { follower.ToString(), "Script", "Scripts[0].Fields.Target" }, { follower.ToString(), "ValidatorTarget", "Target" } });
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
		// both; Harbour, open with only unsaved edits, has a primary camera. With both naming the island, its Speaker reports
		// neither code, with either scope. Each code then follows the worlds as they are at each validation: Harbour's Viewer
		// trading its camera for an AudioListener brings back only SCENE_NO_PRIMARY_CAMERA, and without the listener too,
		// both.
		TEST_CASE("ProjectValidator: an island whose worlds have a primary camera and a listener reports neither code")
		{
			Test::EditorTestFixture fixture("ValidatorIslandViewers");
			const AssetHandle island = OpenIslandScene(fixture);
			EditorContext& editor = fixture.GetEditor();
			AddIslandSpeaker(editor);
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

			// Edits Harbour's Viewer through `change`, then validates the island with the scene scope: the viewer codes it reports.
			const auto editHarbour = [&editor, &harbourId, islandId, viewer = harbour.Viewer](auto change)
			{
				REQUIRE(editor.ActivateScene(*harbourId).has_value());
				{
					SceneEdit edit(editor, "Viewer");
					change(editor.GetScene().FindEntityByID(viewer));
					REQUIRE(edit.Commit().has_value());
				}
				REQUIRE(editor.ActivateScene(islandId).has_value());
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
				REQUIRE_MESSAGE(report.has_value(), (report ? "" : report.error().ToString()));
				INFO(DescribeSubSceneDiagnostics(*report));
				return FindIslandViewerCodes(*report);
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
	}

}
