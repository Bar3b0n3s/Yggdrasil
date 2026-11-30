#include "TestsPCH.h"
#include "EditorCore/Play/EditorPlayController.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"
#include "Support/AutomationTestClient.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <string>

// Editor play of a world with islands (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G and 3H): an open
// island tab plays with its unsaved edits, a recording refuses one, and play.state and stats.get report the session's islands.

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

	}

	TEST_SUITE("EditorCore")
	{
		// Decision 3G: Play copies each open tab whose scene a SubScene of the played document names, so the island plays with its
		// unsaved edits as the world does; play.state lists the anchor with its island Loaded at tick 0 and stats.get counts it.
		TEST_CASE("EditorPlayController: Play loads an open island with its unsaved edits")
		{
			Test::AutomationFixture setup("PlayOpenIsland");
			static_cast<void>(MakeWorldWithOpenIsland(setup));
			const Result<Json> started = setup.Call("play.start", Json{ { "lockstep", true } });
			REQUIRE_MESSAGE(started, (started ? "" : started.error().ToString()));
			PlaySession* session = setup.GetEditor().GetPlay().GetSession();
			REQUIRE(session != nullptr);
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Harbour").IsValid());
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Unsaved").IsValid());

			const Result<Json> state = setup.Call("play.state", Json::object());
			REQUIRE(state);
			REQUIRE((*state)["subScenes"].size() == 1);
			const Json& landfall = (*state)["subScenes"][0];
			CHECK(landfall["path"] == Json("/Landfall"));
			CHECK(landfall["anchor"] == Json(session->GetScene().FindEntityByPath("/Landfall").GetUUID().ToString()));
			CHECK(landfall["scene"] == Json("Assets/Scenes/Island.scene"));
			CHECK(landfall["state"] == Json("Loaded"));
			CHECK(landfall["activationTick"] == Json(0));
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
	}

}
