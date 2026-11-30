#include "TestsPCH.h"
#include "EditorCore/Automation/ViewportPickMethods.h"

#include "EditorCore/EditorContext.h"
#include "EditorCore/Viewport/EditorViewportState.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Support/AutomationTestClient.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

// viewport.pick through the scene view's world context (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G;
// the W50.2 review, finding 5; ledger cc6046af), as a click on the Scene view picks: a world's island item as its anchor, nothing
// around an island.

namespace Engine {

	namespace {

		// The active scene's entity `name`, a built-in cube at `position`.
		void AddCube(Test::AutomationFixture& setup, std::string_view name, const Json& position)
		{
			const Result<Json> created = setup.Call("entity.create", Json{ { "name", name }, { "components", { { "Transform", { { "Translation", position } } }, { "MeshRenderer", { { "Mesh", "engine://Meshes/Cube" } } } } } });
			REQUIRE_MESSAGE(created, (created ? "" : created.error().ToString()));
		}

		// The scene view's camera at (x, 0, 5) looking at (x, 0, 0), and a pick of its centre pixel.
		Json PickFrom(Test::AutomationFixture& setup, float x)
		{
			ExplicitRenderCamera camera;
			camera.Position = { x, 0, 5 };
			camera.Target = { x, 0, 0 };
			REQUIRE(setup.GetEditor().GetViewportState().SetCamera(camera));
			const Result<Json> picked = setup.Call("viewport.pick", Json{ { "x", 2 }, { "y", 1 }, { "view", "scene" } });
			REQUIRE_MESSAGE(picked, (picked ? "" : picked.error().ToString()));
			return (*picked)["raycast"];
		}

	}

	TEST_SUITE("Automation")
	{
		// The world (Main.scene) holds a camera, a Wall at x = 3 and the anchor Landfall naming Isle.scene, whose Rock stands at the
		// origin; the island is saved and closed, so the context loads it from its asset. In the world's tab a pick of the rock is
		// Landfall's, and of the wall the wall; off, the rock is not there. In the island's tab (open again) its own rock is its
		// own, and the world's wall around it is no hit, as a click there selects nothing.
		TEST_CASE("ViewportPick: the scene view picks through the world context as a click does")
		{
			Test::AutomationFixture setup("PickWorldContext");
			REQUIRE(setup.GetEditor().GetViewportState().SetPixelSize(ViewportView::Scene, glm::uvec2(5, 3)));
			REQUIRE(setup.Call("entity.create", Json{ { "name", "Camera" }, { "components", { { "Transform", { { "Translation", { 0, 0, 5 } } } }, { "Camera", { { "Primary", true } } } } } }));
			AddCube(setup, "Wall", Json::array({ 3, 0, 0 }));
			REQUIRE(setup.Call("scene.save", Json::object()));
			const Result<Json> island = setup.Call("scene.new", Json{ { "path", "Assets/Scenes/Isle.scene" }, { "keepOpen", true } });
			REQUIRE_MESSAGE(island, (island ? "" : island.error().ToString()));
			AddCube(setup, "Rock", Json::array({ 0, 0, 0 }));
			REQUIRE(setup.Call("scene.save", Json::object()));
			REQUIRE(setup.Call("project.refreshAssets", Json::object()));
			REQUIRE(setup.Call("scene.close", Json{ { "scene", (*island)["id"] } }));
			const Result<Json> anchor = setup.Call("entity.create", Json{ { "name", "Landfall" }, { "components", { { "SubScene", { { "Scene", "Assets/Scenes/Isle.scene" } } } } } });
			REQUIRE_MESSAGE(anchor, (anchor ? "" : anchor.error().ToString()));
			REQUIRE(setup.Call("scene.save", Json::object()));

			// Off: the world's tab shows the world alone.
			CHECK(PickFrom(setup, 0.0f)["hit"] == Json(false));
			REQUIRE(setup.Call("viewport.setOptions", Json{ { "worldContext", "Assets/Scenes/Main.scene" } }));
			const Json rock = PickFrom(setup, 0.0f);
			REQUIRE(rock["hit"] == Json(true));
			CHECK(rock["entity"]["name"] == Json("Landfall"));
			CHECK(JsonReader(rock["distance"]).ReadFloat().value_or(0.0f) == doctest::Approx(4.5f));
			CHECK(PickFrom(setup, 3.0f)["entity"]["name"] == Json("Wall"));

			// The island's tab: its own rock, and the world's wall as no hit.
			REQUIRE(setup.Call("scene.open", Json{ { "path", "Assets/Scenes/Isle.scene" }, { "keepOpen", true } }));
			CHECK(PickFrom(setup, 0.0f)["entity"]["name"] == Json("Rock"));
			CHECK(PickFrom(setup, 3.0f)["hit"] == Json(false));
			REQUIRE(setup.Call("viewport.setOptions", Json{ { "worldContext", "" } }));
			CHECK(PickFrom(setup, 3.0f)["hit"] == Json(false));
		}
	}

}
