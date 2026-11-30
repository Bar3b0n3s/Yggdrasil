#include "TestsPCH.h"

#include "EditorCore/Automation/FoliageMethods.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Support/AutomationTestClient.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// foliage.edit (M49, Docs/Decisions/0068-m49-scatter.md decision 3C): each tool through the method on the scene it targets,
// its refusals at their params and the play scene's refusal. Its round trip against EditFoliage and the editor's stroke is
// FoliageEditingTests.cpp's.

namespace Engine {

	namespace {

		constexpr std::string_view GroundPath = "Assets/Terrain/Ground.heightfield";

		Json CallFoliageOrFail(Test::AutomationFixture& setup, std::string_view method, const Json& params)
		{
			Result<Json> result = setup.Call(method, params);
			INFO(std::string(method));
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			return std::move(*result);
		}

		// The instances `relative` holds now, as the editor's asset manager loads them.
		AssetRef<FoliageData> LoadInstances(Test::AutomationFixture& setup, std::string_view relative)
		{
			EditorAssetManager& assets = setup.GetEditor().GetAssets();
			const std::optional<AssetHandle> handle = assets.Resolve(relative);
			REQUIRE(handle.has_value());
			const Result<AssetRef<Asset>> loaded = assets.Load(*handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<FoliageData> foliage = AssetCast<FoliageData>(*loaded);
			REQUIRE(foliage != nullptr);
			return foliage;
		}

	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("FoliageMethods: foliage.edit applies each tool on the target scene and refuses the play scene")
		{
			Test::AutomationFixture setup("FoliageEditMethod");
			CallFoliageOrFail(setup, "asset.create", Json{ { "type", "Heightfield" }, { "path", std::string(GroundPath) } });
			// The terrain at (10, 2, -6) scaled 2 along X and Z: local (x, z) is world (10 + 2x, -6 + 2z). Layer 0 a cube scatter,
			// layer 1 without a mesh.
			const Json layers = Json::array({ Json{ { "Mesh", "engine://Meshes/Cube" }, { "Spacing", 2 }, { "Seed", 11 } }, Json::object() });
			const Json components{ { "Transform", Json{ { "Translation", Json::array({ 10, 2, -6 }) }, { "Scale", Json::array({ 2, 1, 2 }) } } },
				{ "Terrain", Json{ { "Heightfield", std::string(GroundPath) }, { "Size", Json::array({ 32, 32 }) }, { "HeightScale", 8 } } },
				{ "Foliage", Json{ { "Layers", layers } } } };
			CallFoliageOrFail(setup, "entity.create", Json{ { "name", "Meadow" }, { "components", components } });
			CallFoliageOrFail(setup, "entity.create", Json{ { "name", "Plain" } });
			// Another scene becomes the active one; the stroke targets the first by its "scene".
			CallFoliageOrFail(setup, "scene.new", Json{ { "path", "Assets/Scenes/Other.scene" }, { "keepOpen", true } });
			const auto edit = [&setup](Json params)
			{
				params["scene"] = "Assets/Scenes/Main.scene";
				if (!params.contains("entity"))
					params["entity"] = "/Meadow";
				return CallFoliageOrFail(setup, "foliage.edit", params);
			};

			// Fill: 16 x 16 grid cells over the 32 m terrain, every one kept at the layer's default density; the first edit makes
			// the instances.
			const Json filled = edit(Json{ { "tool", "Fill" }, { "layer", 0 } });
			CHECK(filled["createdInstances"] == Json(true));
			CHECK(filled["added"] == Json(256));
			CHECK(filled["instances"] == Json(256));
			CHECK(filled["entity"]["name"] == Json("Meadow"));
			const std::string path = JsonReader(filled["path"]).ReadString().value_or(std::string());
			CHECK(LoadInstances(setup, path)->Layers.at(0).size() == 256);
			// Erase at full strength under a dab of 4 m (local) about local (8, 8): world (26, ?, 10), radius 4 in local metres.
			const Json erased = edit(Json{ { "tool", "Erase" }, { "layer", 0 }, { "points", Json::array({ Json::array({ 26, 5, 10 }) }) }, { "radius", 4 } });
			CHECK(erased["removed"] > Json(5));
			CHECK(erased["added"] == Json(0));
			const uint32_t afterErase = JsonReader(erased["instances"]).ReadUInt32().value_or(0);
			CHECK(afterErase == 256 - JsonReader(erased["removed"]).ReadUInt32().value_or(0));
			// Paint over the same dab refills the erased cells.
			const Json painted = edit(Json{ { "tool", "Paint" }, { "layer", 0 }, { "points", Json::array({ Json::array({ 26, 5, 10 }) }) }, { "radius", 4 } });
			CHECK(painted["added"] == erased["removed"]);
			CHECK(painted["instances"] == Json(256));
			// Place two instances.
			const Json placed = edit(Json{ { "tool", "Place" }, { "layer", 0 }, { "points", Json::array({ Json::array({ 11, 0, -5 }), Json::array({ 40, 0, 40 }) }) } });
			CHECK(placed["added"] == Json(2));
			CHECK(placed["instances"] == Json(258));
			// Snap on the flat terrain they stand on moves nothing; Clear empties the layer.
			const Json snapped = edit(Json{ { "tool", "Snap" }, { "layer", 0 } });
			CHECK(snapped["moved"] == Json(0));
			const Json cleared = edit(Json{ { "tool", "Clear" }, { "layer", 0 } });
			CHECK(cleared["removed"] == Json(258));
			CHECK(cleared["instances"] == Json(0));
			CHECK(LoadInstances(setup, path)->Layers.empty());

			// The refusals, located at their params; none writes anything.
			const auto refusedAt = [&setup](Json params, std::string_view code, std::string_view pointer)
			{
				CAPTURE(params.dump());
				params["scene"] = "Assets/Scenes/Main.scene";
				if (!params.contains("entity"))
					params["entity"] = "/Meadow";
				if (!params.contains("layer"))
					params["layer"] = 0;
				const Json refused = setup.Request("foliage.edit", params);
				REQUIRE(refused.contains("error"));
				CHECK(refused["error"]["data"]["errorCode"] == Json(std::string(code)));
				if (!pointer.empty())
					CHECK(refused["error"]["data"]["location"]["pointer"] == Json(std::string(pointer)));
			};
			const Json dab = Json::array({ Json::array({ 26, 5, 10 }) });
			Json manyPoints = Json::array();
			for (int index = 0; index < 4097; ++index)
				manyPoints.push_back(Json::array({ 26, 5, 10 }));
			refusedAt(Json{ { "tool", "Paint" } }, "InvalidArgument", "/points");
			refusedAt(Json{ { "tool", "Fill" }, { "points", dab } }, "InvalidArgument", "/points");
			refusedAt(Json{ { "tool", "Erase" }, { "points", std::move(manyPoints) } }, "InvalidArgument", "/points");
			refusedAt(Json{ { "tool", "Paint" }, { "points", dab }, { "radius", 0 } }, "InvalidArgument", "/radius");
			refusedAt(Json{ { "tool", "Paint" }, { "points", dab }, { "strength", 1.5 } }, "InvalidArgument", "/strength");
			refusedAt(Json{ { "tool", "Fill" }, { "layer", 2 } }, "InvalidArgument", "/layer");
			refusedAt(Json{ { "tool", "Fill" }, { "layer", 1 } }, "InvalidArgument", "/layer");
			refusedAt(Json{ { "tool", "Place" }, { "points", Json::array({ Json::array({ 200, 0, 0 }) }) } }, "InvalidArgument", "/points/0");
			refusedAt(Json{ { "tool", "Fill" }, { "entity", "/Missing" } }, "NotFound", "/entity");
			refusedAt(Json{ { "tool", "Fill" }, { "entity", "/Plain" } }, "InvalidArgument", "/entity");

			// The W49.1 review (findings 2 and 3), on the edit scene made active again: each refusal below leaves the instances'
			// bytes as they were.
			CallFoliageOrFail(setup, "scene.activate", Json{ { "scene", "Assets/Scenes/Main.scene" } });
			const VfsPath source = VfsPath::Create("project", path).value_or(VfsPath());
			const Buffer kept = setup.GetEditor().GetVfs().ReadFile(source).value_or(Buffer());
			REQUIRE_FALSE(kept.empty());
			const auto keptBytes = [&setup, &source, &kept]()
			{
				return setup.GetEditor().GetVfs().ReadFile(source).value_or(Buffer()) == kept;
			};
			// A point farther than MaxFoliageCoordinate from the terrain's origin (world X 1e30 is local X 5e29).
			refusedAt(Json{ { "tool", "Paint" }, { "points", Json::array({ Json::array({ 1.0e30, 0, 0 }) }) } }, "InvalidArgument", "/points/0");
			CHECK(keptBytes());
			// A layer whose Fill would pass MaxFoliageInstances: Spacing 0.05 over the 32 m terrain keeps 640 x 640 cells.
			Json fine = layers;
			fine[0]["Spacing"] = 0.05;
			CallFoliageOrFail(setup, "entity.update", Json{ { "entity", "/Meadow" }, { "components", Json{ { "Foliage", Json{ { "Layers", fine } } } } } });
			refusedAt(Json{ { "tool", "Fill" } }, "InvalidArgument", "/entity");
			CHECK(keptBytes());
			CallFoliageOrFail(setup, "entity.update", Json{ { "entity", "/Meadow" }, { "components", Json{ { "Foliage", Json{ { "Layers", layers } } } } } });
			// Instances that do not read: ImportFailed, and the file is left for the user to recreate.
			const Buffer broken{ std::byte{ 'E' }, std::byte{ 'F' }, std::byte{ 'O' } };
			REQUIRE(setup.GetEditor().WriteProjectFile(source, broken).has_value());
			refusedAt(Json{ { "tool", "Fill" } }, "ImportFailed", "");
			CHECK(setup.GetEditor().GetVfs().ReadFile(source).value_or(Buffer()) == broken);
			REQUIRE(setup.GetEditor().WriteProjectFile(source, kept).has_value());
			// A Terrain without a Heightfield, and one whose SplatMap is not a .png.
			const Json scatter = Json::array({ Json{ { "Mesh", "engine://Meshes/Cube" } } });
			CallFoliageOrFail(setup, "entity.create",
				Json{ { "name", "Bare" }, { "components", Json{ { "Terrain", Json::object() }, { "Foliage", Json{ { "Layers", scatter } } } } } });
			refusedAt(Json{ { "tool", "Fill" }, { "entity", "/Bare" } }, "NotFound", "/entity");
			const std::string photo = (Test::GetTestDataPath("Assets/Textures") / "Photo.jpg").generic_string();
			CallFoliageOrFail(setup, "asset.import", Json{ { "source", photo }, { "destDir", "Assets/Textures" } });
			const Json photoTerrain{ { "Heightfield", std::string(GroundPath) }, { "SplatMap", "Assets/Textures/Photo.jpg" } };
			CallFoliageOrFail(setup, "entity.create",
				Json{ { "name", "Photo" }, { "components", Json{ { "Terrain", photoTerrain }, { "Foliage", Json{ { "Layers", scatter } } } } } });
			refusedAt(Json{ { "tool", "Fill" }, { "entity", "/Photo" } }, "InvalidArgument", "/entity");
			CHECK(keptBytes());
			// No run-time edits: the edit scene's foliage waits for the play session to end.
			CallFoliageOrFail(setup, "scene.activate", Json{ { "scene", "Assets/Scenes/Main.scene" } });
			CallFoliageOrFail(setup, "play.start", Json{ { "lockstep", true }, { "mode", "simulate" } });
			refusedAt(Json{ { "tool", "Fill" } }, "InvalidState", "");
			CallFoliageOrFail(setup, "play.stop", Json::object());
			CHECK(LoadInstances(setup, path)->Layers.empty());
		}
	}

}
