#include "TestsPCH.h"
#include "EditorCore/Play/EditorPlayController.h"

#include "EditorCore/EditorContext.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"
#include "Support/AutomationTestClient.h"
#include "Support/ExpectLog.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// Editor play of a world with islands (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G and 3H): an open
// island tab plays with its unsaved edits, a recording refuses one, play.state and stats.get report the session's islands, and
// the asset gate follows each island as Play places it (the W50.2 record).

namespace Engine {

	namespace {

		// A saved island scene Assets/Scenes/Island.scene holding Harbour, left open with an unsaved Unsaved entity, and the main
		// scene active again with an anchor Landfall whose SubScene names the island and loads it at the start. Returns the
		// island's tab.
		OpenSceneId MakeWorldWithOpenIsland(Test::AutomationFixture& setup)
		{
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Camera" }, { "components", Json{ { "Camera", Json{ { "Primary", true } } } } } }));
			const Result<Json> created = setup.Call("scene.new", Json{ { "path", "Assets/Scenes/Island.scene" }, { "keepOpen", true } });
			REQUIRE_MESSAGE(created, (created ? "" : created.error().ToString()));
			const OpenSceneId island = setup.GetEditor().GetActiveSceneId();
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Harbour" } }));
			REQUIRE(setup.Call("scene.save", Json::object()));
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Unsaved" } }));
			const Result<VfsPath> mainPath = VfsPath::Parse("project://Assets/Scenes/Main.scene");
			REQUIRE(mainPath.has_value());
			const OpenSceneId main = setup.GetEditor().FindOpenScene(*mainPath);
			REQUIRE(main != NoOpenScene);
			REQUIRE(setup.Call("scene.activate", Json{ { "scene", main } }));
			const Result<Json> anchor = setup.Call("entity.create",
				Json{ { "name", "Landfall" }, { "components", Json{ { "SubScene", Json{ { "Scene", "Assets/Scenes/Island.scene" }, { "LoadOnStart", true } } } } } });
			REQUIRE_MESSAGE(anchor, (anchor ? "" : anchor.error().ToString()));
			REQUIRE(setup.Call("scene.save", Json::object()));
			return island;
		}

		// Writes `text` to the project file `path` through the editor's write path.
		void WriteProjectText(EditorContext& editor, std::string_view path, std::string_view text)
		{
			const Result<VfsPath> file = VfsPath::Create("project", path);
			REQUIRE(file.has_value());
			REQUIRE(editor.WriteProjectFile(*file, std::as_bytes(std::span(text.data(), text.size()))).has_value());
		}

		// A texture whose source does not import (its failure the expected Error log) and Assets/Materials/OverBroken.material
		// over it, which imports, so an asset is in error and the gate runs; returns the material's handle.
		AssetHandle WriteMaterialOverBrokenTexture(EditorContext& editor)
		{
			WriteProjectText(editor, "Assets/Textures/Broken.png", "not a png");
			{
				const Test::ExpectLog texture(LogLevel::Error, "Assets/Textures/Broken.png");
				REQUIRE(editor.GetAssets().Refresh().has_value());
			}
			const AssetHandle texture = editor.GetAssets().Resolve("Assets/Textures/Broken.png").value_or(AssetHandle());
			REQUIRE(texture.IsValid());
			WriteProjectText(editor, "Assets/Materials/OverBroken.material",
				std::format(R"({{"Format": "Material", "Version": 2, "BaseColorMap": "{}"}})", texture.ToString()));
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const AssetHandle material = editor.GetAssets().Resolve("Assets/Materials/OverBroken.material").value_or(AssetHandle());
			REQUIRE(material.IsValid());
			REQUIRE(editor.GetAssets().HasErrorDiagnostics());
			return material;
		}

		// The open scene of the project path `path` made the active one.
		void ActivateScene(Test::AutomationFixture& setup, std::string_view path)
		{
			const Result<VfsPath> file = VfsPath::Create("project", path);
			REQUIRE(file.has_value());
			const OpenSceneId id = setup.GetEditor().FindOpenScene(*file);
			REQUIRE(id != NoOpenScene);
			REQUIRE(setup.Call("scene.activate", Json{ { "scene", id } }));
		}

		// The active scene's entity Box, an edit drawing the built-in cube with Assets/Materials/OverBroken.material.
		void AddBox(Test::AutomationFixture& setup)
		{
			const Result<Json> box = setup.Call("entity.create", Json{ { "name", "Box" }, { "components", Json{ { "MeshRenderer", Json{ { "Mesh", "engine://Meshes/Cube" }, { "Materials", Json::array({ "Assets/Materials/OverBroken.material" }) } } } } } });
			REQUIRE_MESSAGE(box, (box ? "" : box.error().ToString()));
		}

		// Main.scene (active and saved) gains the anchor Landfall naming the scene `island` and is saved.
		void AddAnchor(Test::AutomationFixture& setup, std::string_view island)
		{
			const Result<Json> anchor = setup.Call("entity.create", Json{ { "name", "Landfall" }, { "components", Json{ { "SubScene", Json{ { "Scene", island } } } } } });
			REQUIRE_MESSAGE(anchor, (anchor ? "" : anchor.error().ToString()));
			REQUIRE(setup.Call("scene.save", Json::object()));
		}

		// play.start of the open scene: refused (InvalidState, its message naming each of `named`), or, with none, started and
		// stopped.
		void CheckPlay(Test::AutomationFixture& setup, std::initializer_list<std::string_view> named)
		{
			const Result<Json> started = setup.Call("play.start", Json::object());
			if (named.size() == 0)
			{
				REQUIRE_MESSAGE(started, (started ? "" : started.error().ToString()));
				REQUIRE(setup.Call("play.stop", Json::object()));
				return;
			}
			REQUIRE_FALSE(started.has_value());
			CHECK(started.error().GetCode() == ErrorCode::InvalidState);
			for (const std::string_view text : named)
				CHECK_MESSAGE(started.error().GetMessageText().contains(text), started.error().GetMessageText());
			CHECK(setup.GetEditor().GetPlay().GetSession() == nullptr);
		}

		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): an island Assets/Scenes/<name>.scene whose Rock
		// draws the built-in cube with its own material Assets/Materials/<name>.material, which is released (registered, not
		// loaded), so the first session that places the island streams it; Main.scene active again. Returns the material.
		AssetHandle MakeIsland(Test::AutomationFixture& setup, std::string_view name)
		{
			const std::string material = std::format("Assets/Materials/{}.material", name);
			REQUIRE(setup.Call("asset.create", Json{ { "type", "Material" }, { "path", material } }));
			const Result<Json> created = setup.Call("scene.new", Json{ { "path", std::format("Assets/Scenes/{}.scene", name) }, { "keepOpen", true } });
			REQUIRE_MESSAGE(created, (created ? "" : created.error().ToString()));
			const Result<Json> rock = setup.Call("entity.create",
				Json{ { "name", "Rock" }, { "components", Json{ { "MeshRenderer", Json{ { "Mesh", "engine://Meshes/Cube" }, { "Materials", Json::array({ material }) } } } } } });
			REQUIRE_MESSAGE(rock, (rock ? "" : rock.error().ToString()));
			REQUIRE(setup.Call("scene.close", Json{ { "save", true } }));
			ActivateScene(setup, "Assets/Scenes/Main.scene");
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			EditorAssetManager& assets = setup.GetEditor().GetAssets();
			const AssetHandle handle = assets.Resolve(material).value_or(AssetHandle());
			REQUIRE(handle.IsValid());
			REQUIRE(assets.Release(handle).has_value());
			return handle;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// Decision 3G: Play copies each open tab whose scene a SubScene of the played document names, so the island plays with its
		// unsaved edits as the world does; play.state lists the anchor with its island Loaded at tick 0 and stats.get counts it.
		// The lead's W50.2 review (finding 6): play.state's other rows, a Failed anchor without a Scene ("" for its scene), a
		// Preparing one with its activation tick, and one naming a handle no asset has (its 16 hex digits).
		TEST_CASE("EditorPlayController: Play loads an open island with its unsaved edits")
		{
			Test::AutomationFixture setup("PlayOpenIsland");
			static_cast<void>(MakeWorldWithOpenIsland(setup));
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Nowhere" }, { "components", Json{ { "SubScene", Json{ { "LoadOnStart", true } } } } } }));
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Later" }, { "components", Json{ { "SubScene", Json{ { "Scene", "Assets/Scenes/Island.scene" } } } } } }));
			REQUIRE(setup.Call("scene.save", Json::object()));
			std::optional<Test::ExpectLog> noScene;
			noScene.emplace(LogLevel::Error, "names no scene");
			const Result<Json> started = setup.Call("play.start", Json{ { "lockstep", true } });
			REQUIRE_MESSAGE(started, (started ? "" : started.error().ToString()));
			noScene.reset();
			PlaySession* session = setup.GetEditor().GetPlay().GetSession();
			REQUIRE(session != nullptr);
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Harbour").IsValid());
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Unsaved").IsValid());

			const Result<Json> requested = setup.Call("script.eval", Json{ { "context", "play" }, { "code", "Scene.FindByPath('/Later').SubScene:Load()" } });
			REQUIRE_MESSAGE(requested, (requested ? "" : requested.error().ToString()));
			const AssetHandle ghost{ 0x00000000deadbeef };
			SubSceneComponent unknown{};
			unknown.Scene.SetHandle(ghost);
			session->GetScene().CreateEntity("Ghost").AddComponent<SubSceneComponent>(unknown);
			const Result<Json> state = setup.Call("play.state", Json::object());
			REQUIRE(state);
			REQUIRE((*state)["subScenes"].size() == 4);
			const Json& landfall = (*state)["subScenes"][0];
			CHECK(landfall["path"] == Json("/Landfall"));
			CHECK(landfall["anchor"] == Json(session->GetScene().FindEntityByPath("/Landfall").GetUUID().ToString()));
			CHECK(landfall["scene"] == Json("Assets/Scenes/Island.scene"));
			CHECK(landfall["state"] == Json("Loaded"));
			CHECK(landfall["activationTick"] == Json(0));
			const Json& nowhere = (*state)["subScenes"][1];
			CHECK(nowhere["path"] == Json("/Nowhere"));
			CHECK(nowhere["scene"] == Json(""));
			CHECK(nowhere["state"] == Json("Failed"));
			const Json& later = (*state)["subScenes"][2];
			const SubSceneComponent& laterAnchor = session->GetScene().FindEntityByPath("/Later").GetComponent<SubSceneComponent>();
			CHECK(later["state"] == Json("Preparing"));
			CHECK(laterAnchor.ActivationTick >= laterAnchor.ActivationDelayTicks);
			CHECK(later["activationTick"] == Json(laterAnchor.ActivationTick));
			const Json& unknownRow = (*state)["subScenes"][3];
			CHECK(unknownRow["path"] == Json("/Ghost"));
			CHECK(unknownRow["scene"] == Json(ghost.ToString()));
			const Result<Json> stats = setup.Call("stats.get", Json::object());
			REQUIRE(stats);
			CHECK((*stats)["subScenesLoaded"] == Json(1));
			CHECK((*stats)["subSceneEntities"] == Json(2));

			REQUIRE(setup.Call("play.stop", Json::object()));
			const Result<Json> stopped = setup.Call("stats.get", Json::object());
			REQUIRE(stopped);
			CHECK((*stopped)["subScenesLoaded"] == Json(0));
			const Result<Json> edit = setup.Call("play.state", Json::object());
			REQUIRE(edit);
			CHECK((*edit)["subScenes"].empty());
		}

		// The lead's W50.2 review decision (finding 1; ledger cc6046af): entity.create in the play scene under an island's member makes
		// an entity of that island, as a script's Scene.CreateEntity does, so the unload takes it; one made at the world's root
		// stays, and an edit-scene creation is unchanged.
		TEST_CASE("EditorPlayController: entity.create in play under an island's entity makes an entity of the island")
		{
			Test::AutomationFixture setup("PlayCreateInIsland");
			static_cast<void>(MakeWorldWithOpenIsland(setup));
			const Result<Json> started = setup.Call("play.start", Json{ { "lockstep", true } });
			REQUIRE_MESSAGE(started, (started ? "" : started.error().ToString()));
			PlaySession* session = setup.GetEditor().GetPlay().GetSession();
			REQUIRE(session != nullptr);
			const Result<Json> crate = setup.Call("entity.create", Json{ { "name", "Crate" }, { "parent", "/Landfall/Harbour" }, { "target", "play" } });
			REQUIRE_MESSAGE(crate, (crate ? "" : crate.error().ToString()));
			const Result<Json> buoy = setup.Call("entity.create", Json{ { "name", "Buoy" }, { "target", "play" } });
			REQUIRE_MESSAGE(buoy, (buoy ? "" : buoy.error().ToString()));
			Scene& scene = session->GetScene();
			const UUID crateId = scene.FindEntityByPath("/Landfall/Harbour/Crate").GetUUID();
			const UUID buoyId = scene.FindEntityByPath("/Buoy").GetUUID();
			REQUIRE(crateId.IsValid());
			REQUIRE(buoyId.IsValid());
			const Result<Json> released = setup.Call("script.eval", Json{ { "context", "play" }, { "code", "Scene.FindByPath('/Landfall').SubScene:Unload()" } });
			REQUIRE_MESSAGE(released, (released ? "" : released.error().ToString()));
			const Result<Json> stepped = setup.Call("play.step", Json{ { "ticks", 1 }, { "render", "None" } });
			REQUIRE_MESSAGE(stepped, (stepped ? "" : stepped.error().ToString()));
			CHECK(scene.FindEntityByPath("/Landfall").GetComponent<SubSceneComponent>().State == SubSceneState::Unloaded);
			CHECK_FALSE(scene.FindEntityByID(crateId).IsValid());
			CHECK(scene.FindEntityByID(buoyId).IsValid());
			REQUIRE(setup.Call("play.stop", Json::object()));
		}

		// Decision 3G: a replay loads every island from its file, so input.record refuses an open island with unsaved changes as
		// it refuses the recorded scene's own; once the island is saved the recording starts.
		TEST_CASE("EditorPlayController: a recording refuses an open island with unsaved changes")
		{
			Test::AutomationFixture setup("RecordOpenIsland");
			const OpenSceneId island = MakeWorldWithOpenIsland(setup);
			const Result<Json> refused = setup.Call("input.record", Json{ { "action", "start" } });
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::InvalidState);
			CHECK(refused.error().GetMessageText().contains("Assets/Scenes/Island.scene"));
			CHECK(setup.GetEditor().GetPlay().GetSession() == nullptr);

			REQUIRE(setup.Call("scene.save", Json{ { "scene", island } }));
			const Result<Json> recording = setup.Call("input.record", Json{ { "action", "start" } });
			REQUIRE_MESSAGE(recording, (recording ? "" : recording.error().ToString()));
			CHECK(setup.GetEditor().GetPlay().GetSession() != nullptr);
		}

		// The lead's W50.2 review, finding 1, and its decision: only Play, Simulate and play.start place an open island tab's
		// unsaved edits. A replay and a test run place every island from its file, as the world, so a replay recorded with the
		// island saved verifies at its recorded hash (the Runtime's) and a suite finds the saved island; the asset gate reads the
		// island each session places, so play.start is refused for the tab's broken box while the replay and the suite play.
		// Before the fix both placed the tab's box: the replay's hash differed and the suite failed.
		TEST_CASE("EditorPlayController: a replay and a test run place every island from its file, not an open tab's unsaved edits")
		{
			Test::AutomationFixture setup("ReplayOpenIsland");
			static_cast<void>(WriteMaterialOverBrokenTexture(setup.GetEditor()));
			const OpenSceneId island = MakeWorldWithOpenIsland(setup);
			REQUIRE(setup.Call("scene.save", Json{ { "scene", island } }));
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			REQUIRE(setup.Call("input.record", Json{ { "action", "start" } }));
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 10 }, { "render", "none" } }));
			const std::string replay = "Assets/Tests/Island.replay";
			const Result<Json> recorded = setup.Call("input.record", Json{ { "action", "stop" }, { "path", replay } });
			REQUIRE_MESSAGE(recorded, (recorded ? "" : recorded.error().ToString()));
			REQUIRE(setup.Call("play.stop", Json::object()));

			// The island's tab gains an unsaved box over the broken texture.
			ActivateScene(setup, "Assets/Scenes/Island.scene");
			AddBox(setup);
			ActivateScene(setup, "Assets/Scenes/Main.scene");
			CheckPlay(setup, { "Assets/Textures/Broken.png", "Assets/Scenes/Island.scene" });

			const Result<Json> replayed = setup.Call("input.replay", Json{ { "path", replay }, { "verify", true }, { "strictHash", true } });
			REQUIRE_MESSAGE(replayed, (replayed ? "" : replayed.error().ToString()));
			CHECK((*replayed)["passed"] == Json(true));
			CHECK((*replayed)["stateHash"] == (*recorded)["stateHash"]);
			if (setup.GetEditor().GetPlay().GetSession() != nullptr)
				REQUIRE(setup.Call("play.stop", Json::object()));

			REQUIRE(setup.Call("script.write", Json{ { "path", "Assets/Tests/Islands.test.luau" }, { "source", "return Test.Suite('Islands', function()\n"
																											   "Test.Case('places the saved island', function()\n"
																											   "Test.Expect(Scene.FindByPath('/Landfall/Harbour') ~= nil)\n"
																											   "Test.Expect(Scene.FindByPath('/Landfall/Box') == nil)\n"
																											   "end)\nend)" } }));
			REQUIRE(setup.Call("project.setSettings", Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Islands.test.luau" }, { "Scene", "Assets/Scenes/Main.scene" }, { "Modes", Json::array({ "Editor" }) } } }) } } } } } }));
			const Result<Json> run = setup.Call("test.run", Json::object());
			REQUIRE_MESSAGE(run, (run ? "" : run.error().ToString()));
			CHECK_MESSAGE((*run)["passed"] == Json(true), run->dump());
		}

		// The W50.2 record (the lead's decision): the asset gate follows each island the played scene's SubScenes name as Play
		// places it, so an open island's unsaved reference to an asset in error refuses play, removing it lets play start, and
		// a closed island is read from its asset. Before, the gate followed no Scene asset and every case here played.
		TEST_CASE("EditorPlayController: the play gate refuses an island that references an asset in error, reading an open island's unsaved edits")
		{
			Test::AutomationFixture setup("PlayIslandGate");
			static_cast<void>(WriteMaterialOverBrokenTexture(setup.GetEditor()));
			REQUIRE(setup.Call("scene.save", Json::object()));
			REQUIRE(setup.Call("scene.new", Json{ { "path", "Assets/Scenes/Island.scene" }, { "keepOpen", true } }));
			REQUIRE(setup.Call("scene.save", Json::object()));
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			ActivateScene(setup, "Assets/Scenes/Main.scene");
			AddAnchor(setup, "Assets/Scenes/Island.scene");
			CheckPlay(setup, {});

			// An unsaved box in the island's tab uses the material over the broken texture: refused, naming both.
			ActivateScene(setup, "Assets/Scenes/Island.scene");
			AddBox(setup);
			ActivateScene(setup, "Assets/Scenes/Main.scene");
			CheckPlay(setup, { "Assets/Textures/Broken.png", "Assets/Scenes/Island.scene" });

			// The unsaved removal plays.
			ActivateScene(setup, "Assets/Scenes/Island.scene");
			REQUIRE(setup.Call("entity.destroy", Json{ { "entities", Json::array({ "/Box" }) } }));
			ActivateScene(setup, "Assets/Scenes/Main.scene");
			CheckPlay(setup, {});

			// Saved with a box and closed, the island is read from its asset: refused.
			ActivateScene(setup, "Assets/Scenes/Island.scene");
			AddBox(setup);
			REQUIRE(setup.Call("scene.close", Json{ { "save", true } }));
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			ActivateScene(setup, "Assets/Scenes/Main.scene");
			CheckPlay(setup, { "Assets/Textures/Broken.png", "Assets/Scenes/Island.scene" });
		}

		// The W50.2 record: an island whose own scene asset is in error (its file does not import) refuses play of the world
		// that places it, naming it.
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): input.replay over play replaces the play session
		// (EditorPlayController::ReplaceSession), preparing the replay's session first. Its start island finds the ledge's
		// material loaded by the play session, which hands it over at its end, and the reef's material, which only the play
		// session's Manual island used, is released; the replay's end then releases the material it inherited. On engine
		// 0.13.0 nothing was released.
		TEST_CASE("EditorPlayController: a replay started over play keeps the assets its islands use and releases the old session's own")
		{
			Test::AutomationFixture setup("ReplayOverPlay");
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Camera" }, { "components", Json{ { "Camera", Json{ { "Primary", true } } } } } }));
			const AssetHandle ledge = MakeIsland(setup, "Ledge");
			const AssetHandle reef = MakeIsland(setup, "Reef");
			REQUIRE(setup.Call("entity.create",
				Json{ { "name", "Landfall" }, { "components", Json{ { "SubScene", Json{ { "Scene", "Assets/Scenes/Ledge.scene" }, { "LoadOnStart", true } } } } } }));
			REQUIRE(setup.Call("entity.create",
				Json{ { "name", "Reef" }, { "components", Json{ { "SubScene", Json{ { "Scene", "Assets/Scenes/Reef.scene" }, { "ActivationDelayTicks", 2 } } } } } }));
			REQUIRE(setup.Call("scene.save", Json::object()));
			EditorAssetManager& assets = setup.GetEditor().GetAssets();
			REQUIRE(setup.Call("input.record", Json{ { "action", "start" } }));
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 4 }, { "render", "none" } }));
			const std::string replay = "Assets/Tests/StartIsland.replay";
			const Result<Json> recorded = setup.Call("input.record", Json{ { "action", "stop" }, { "path", replay } });
			REQUIRE_MESSAGE(recorded, (recorded ? "" : recorded.error().ToString()));
			REQUIRE(setup.Call("play.stop", Json::object()));
			REQUIRE(assets.Release(ledge).has_value());

			// Play: the start island streams the ledge's material, the reef's island, loaded later, the reef's.
			REQUIRE(setup.Call("play.start", Json{ { "paused", true } }));
			REQUIRE(assets.GetState(ledge) == AssetState::Loaded);
			REQUIRE(assets.GetState(reef) == AssetState::Unloaded);
			REQUIRE(setup.Call("script.eval", Json{ { "context", "play" }, { "code", "Scene.FindByName('Reef').SubScene:Load()" } }));
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 4 }, { "render", "none" } }));
			REQUIRE(assets.GetState(reef) == AssetState::Loaded);

			const Result<Json> replayed = setup.Call("input.replay", Json{ { "path", replay } });
			REQUIRE_MESSAGE(replayed, (replayed ? "" : replayed.error().ToString()));
			CHECK(assets.GetState(ledge) == AssetState::Loaded);
			CHECK(assets.GetState(reef) == AssetState::Unloaded);
			if (setup.GetEditor().GetPlay().GetSession() != nullptr)
				REQUIRE(setup.Call("play.stop", Json::object()));
			CHECK(assets.GetState(ledge) == AssetState::Unloaded);
		}

		TEST_CASE("EditorPlayController: the play gate refuses an island whose scene asset is in error")
		{
			Test::AutomationFixture setup("PlayBrokenIsland");
			EditorContext& editor = setup.GetEditor();
			WriteProjectText(editor, "Assets/Scenes/Broken.scene", "{ \"Format\": \"Scene\", ");
			{
				const Test::ExpectLog island(LogLevel::Error, "Assets/Scenes/Broken.scene");
				REQUIRE(editor.GetAssets().Refresh().has_value());
			}
			REQUIRE(editor.GetAssets().HasErrorDiagnostics());
			AddAnchor(setup, "Assets/Scenes/Broken.scene");
			CheckPlay(setup, { "Assets/Scenes/Broken.scene" });
		}
	}

}
