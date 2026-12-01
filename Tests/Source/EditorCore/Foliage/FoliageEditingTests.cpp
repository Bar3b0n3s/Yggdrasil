#include "TestsPCH.h"

#include "EditorCore/Foliage/FoliageEditing.h"

#include "EditorCore/Commands/CommandHistory.h"
#include "EditorCore/EditorActions.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/AutomationTestClient.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// Foliage editing (M49, Docs/Decisions/0068-m49-scatter.md decision 3C): a stroke through EditFoliage, through foliage.edit as
// the editor's foliage brush queues it (EditorActions, the user's origin) and through foliage.edit from an agent writes the
// same bytes, one undo restores them, and a Foliage's first edit makes and assigns its instances.

namespace Engine {

	namespace {

		constexpr std::string_view GroundPath = "Assets/Terrain/Ground.heightfield";

		Json CallOrFail(Test::AutomationFixture& setup, std::string_view method, const Json& params)
		{
			Result<Json> result = setup.Call(method, params);
			INFO(std::string(method));
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			return std::move(*result);
		}

		std::optional<Buffer> ReadProjectBytes(EditorContext& editor, std::string_view relative)
		{
			const VfsPath path = VfsPath::Create("project", relative).value_or(VfsPath());
			Result<Buffer> bytes = editor.GetVfs().ReadFile(path);
			if (!bytes.has_value())
				return std::nullopt;
			return std::move(*bytes);
		}

		// A project with Assets/Terrain/Ground.heightfield (129 x 129, flat) and the entity `name` holding it over 32 x 32 metres
		// at a translated, scaled transform whose inverse is exact, with a Foliage of one cube layer spaced 2 m (and `instances`
		// as its Instances when given). Returns the entity's id.
		UUID CreateFoliage(Test::AutomationFixture& setup, std::string_view name, std::optional<std::string_view> instances = std::nullopt)
		{
			if (!ReadProjectBytes(setup.GetEditor(), GroundPath).has_value())
				CallOrFail(setup, "asset.create", Json{ { "type", "Heightfield" }, { "path", std::string(GroundPath) } });
			Json foliage{ { "Layers", Json::array({ Json{ { "Mesh", "engine://Meshes/Cube" }, { "Spacing", 2 }, { "Seed", 3 } } }) } };
			if (instances.has_value())
				foliage["Instances"] = std::string(*instances);
			const Json components{ { "Transform", Json{ { "Translation", Json::array({ 10, 2, -6 }) }, { "Scale", Json::array({ 2, 1, 2 }) } } },
				{ "Terrain", Json{ { "Heightfield", std::string(GroundPath) }, { "Size", Json::array({ 32, 32 }) }, { "HeightScale", 8 } } }, { "Foliage", foliage } };
			const Json created = CallOrFail(setup, "entity.create", Json{ { "name", std::string(name) }, { "components", components } });
			const Result<UUID> id = JsonReader(created["entity"]["id"]).ReadUUID();
			REQUIRE(id.has_value());
			return *id;
		}

		// foliage.edit's params for `stroke` on `entity`, its local points taken to world space by CreateFoliage's transform.
		Json MakeEditParams(UUID entity, const FoliageStroke& stroke, std::string_view tool)
		{
			Json params{ { "entity", entity.ToString() }, { "tool", std::string(tool) }, { "layer", stroke.Layer } };
			if (!stroke.Points.empty())
			{
				Json points = Json::array();
				for (const glm::vec2 point : stroke.Points)
					points.push_back(Json::array({ 10.0f + 2.0f * point.x, 2.5f, -6.0f + 2.0f * point.y }));
				params["points"] = std::move(points);
				params["radius"] = stroke.Radius;
				params["strength"] = stroke.Strength;
			}
			return params;
		}

		Result<Json> CompleteAction(EditorActions& actions, std::string_view method, const Json& params)
		{
			ENGINE_TRY_ASSIGN(const uint64_t ticket, actions.Submit(method, params));
			actions.Pump();
			ENGINE_TRY_ASSIGN(std::optional<Result<Json>> completion, actions.TakeResult(ticket));
			REQUIRE(completion.has_value());
			return std::move(*completion);
		}

		const FoliageComponent& GetFoliage(EditorContext& editor, UUID entity)
		{
			const Entity found = editor.GetScene().FindEntityByID(entity);
			REQUIRE(found.IsValid());
			return found.GetComponent<FoliageComponent>();
		}

	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("FoliageEditing: a stroke is one undo step that restores the source's bytes")
		{
			Test::AutomationFixture setup("FoliageEditRoundTrip");
			EditorContext& editor = setup.GetEditor();
			constexpr std::string_view InstancesPath = "Assets/Terrain/Meadow.foliage";
			CallOrFail(setup, "asset.create", Json{ { "type", "Foliage" }, { "path", std::string(InstancesPath) } });
			const std::optional<Buffer> empty = ReadProjectBytes(editor, InstancesPath);
			REQUIRE(empty.has_value());
			CHECK(*empty == WriteFoliageSource(FoliageData()));
			const UUID meadow = CreateFoliage(setup, "Meadow", InstancesPath);
			EditorActions actions(editor, setup.GetClient().GetServer());

			// EditFoliage, the one implementation: a Fill of the 32 m terrain at 2 m, one "Fill Foliage" step.
			const FoliageStroke fill{ .Tool = FoliageTool::Fill, .Layer = 0, .Points = {}, .Radius = 4.0f, .Strength = 1.0f };
			const size_t history = editor.GetHistory().GetUndoCount();
			const Result<FoliageEditResult> direct = EditFoliage(editor, editor.GetActiveSceneId(), meadow, fill);
			REQUIRE_MESSAGE(direct.has_value(), direct.error().ToString());
			CHECK(direct->Path == InstancesPath);
			CHECK_FALSE(direct->CreatedInstances);
			CHECK(direct->Added == 256);
			CHECK(direct->Removed == 0);
			CHECK(direct->Instances == 256);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Fill Foliage");
			const std::optional<Buffer> filled = ReadProjectBytes(editor, InstancesPath);
			REQUIRE(filled.has_value());
			// The reimport published the new instances at once.
			const Result<AssetRef<Asset>> loaded = editor.GetAssets().Load(GetFoliage(editor, meadow).Instances.GetHandle());
			REQUIRE(loaded.has_value());
			const Result<FoliageData> expected = ReadFoliageSource(*filled);
			REQUIRE(expected.has_value());
			CHECK(AssetCast<FoliageData>(*loaded)->Layers == expected->Layers);
			// A Fill over the same rules changes no byte: nothing is written and no step recorded.
			const Result<FoliageEditResult> again = EditFoliage(editor, editor.GetActiveSceneId(), meadow, fill);
			REQUIRE(again.has_value());
			CHECK(again->Added == 0);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, InstancesPath) == empty);

			// The editor's foliage brush queues foliage.edit with the world points it picked (the user's origin), and an agent
			// calls it: both write EditFoliage's bytes, each one step that one undo takes back.
			const FoliageStroke paint{ .Tool = FoliageTool::Paint, .Layer = 0, .Points = { glm::vec2(8.0f, 8.0f), glm::vec2(12.0f, 10.0f) }, .Radius = 5.0f, .Strength = 0.8f };
			const Result<FoliageEditResult> painted = EditFoliage(editor, editor.GetActiveSceneId(), meadow, paint);
			REQUIRE_MESSAGE(painted.has_value(), painted.error().ToString());
			CHECK(painted->Added > 0);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Paint Foliage");
			const std::optional<Buffer> paintedBytes = ReadProjectBytes(editor, InstancesPath);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, InstancesPath) == empty);
			const Json params = MakeEditParams(meadow, paint, "Paint");
			const Result<Json> fromEditor = CompleteAction(actions, "foliage.edit", params);
			REQUIRE_MESSAGE(fromEditor.has_value(), fromEditor.error().ToString());
			CHECK((*fromEditor)["added"] == Json(painted->Added));
			CHECK(ReadProjectBytes(editor, InstancesPath) == paintedBytes);
			CHECK(editor.GetHistory().GetEntries(1).front().Origin == CommandOrigin::User);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, InstancesPath) == empty);
			const Json fromAgent = CallOrFail(setup, "foliage.edit", params);
			CHECK(fromAgent["path"] == Json(std::string(InstancesPath)));
			CHECK(fromAgent["entity"]["id"] == Json(meadow.ToString()));
			CHECK(fromAgent["createdInstances"] == Json(false));
			CHECK(ReadProjectBytes(editor, InstancesPath) == paintedBytes);
			CHECK(editor.GetHistory().GetEntries(1).front().Origin == CommandOrigin::Agent);
			// Redo after undo restores the painted bytes; undo again the empty set.
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, InstancesPath) == empty);
			CallOrFail(setup, "edit.redo", Json::object());
			CHECK(ReadProjectBytes(editor, InstancesPath) == paintedBytes);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, InstancesPath) == empty);
		}

		TEST_CASE("FoliageEditing: the first edit of a Foliage without instances creates and assigns its .foliage")
		{
			Test::AutomationFixture setup("FoliageFirstEdit");
			EditorContext& editor = setup.GetEditor();
			const UUID grove = CreateFoliage(setup, "Grove");
			CHECK_FALSE(GetFoliage(editor, grove).Instances.GetHandle().IsValid());
			const FoliageStroke place{ .Tool = FoliageTool::Place, .Layer = 0, .Points = { glm::vec2(4.0f, 4.0f), glm::vec2(20.0f, 6.0f) }, .Radius = 4.0f, .Strength = 1.0f };
			const std::string path = std::format("Assets/Terrain/Ground.{}.foliage", grove.ToString());
			const size_t history = editor.GetHistory().GetUndoCount();
			const Result<FoliageEditResult> created = EditFoliage(editor, editor.GetActiveSceneId(), grove, place);
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			CHECK(created->Path == path);
			CHECK(created->CreatedInstances);
			CHECK(created->Added == 2);
			CHECK(created->Instances == 2);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Place Foliage");
			const std::optional<Buffer> bytes = ReadProjectBytes(editor, path);
			REQUIRE(bytes.has_value());
			CHECK(ReadProjectBytes(editor, path + ".meta").has_value());
			const std::optional<AssetHandle> handle = editor.GetAssets().Resolve(path);
			REQUIRE(handle.has_value());
			CHECK(editor.GetAssets().GetAssetType(*handle) == AssetType::Foliage);
			CHECK(GetFoliage(editor, grove).Instances.GetHandle() == *handle);
			const Result<FoliageData> read = ReadFoliageSource(*bytes);
			REQUIRE(read.has_value());
			REQUIRE(read->Layers.size() == 1);
			CHECK(read->Layers[0].size() == 2);

			// One undo removes the file and its .meta and clears the assignment; the editor's stroke then makes the same bytes.
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK_FALSE(ReadProjectBytes(editor, path).has_value());
			CHECK_FALSE(ReadProjectBytes(editor, path + ".meta").has_value());
			CHECK_FALSE(GetFoliage(editor, grove).Instances.GetHandle().IsValid());
			const Json made = CallOrFail(setup, "foliage.edit", MakeEditParams(grove, place, "Place"));
			CHECK(made["createdInstances"] == Json(true));
			CHECK(made["path"] == Json(path));
			CHECK(ReadProjectBytes(editor, path) == bytes);

			// Two Foliages on one heightfield get files of their own, and a first edit never overwrites a file at its name: it
			// takes the first free `-<n>` after it.
			const UUID copse = CreateFoliage(setup, "Copse");
			const std::string taken = std::format("Assets/Terrain/Ground.{}.foliage", copse.ToString());
			const Buffer stranger = WriteFoliageSource(FoliageData());
			REQUIRE(editor.WriteProjectFile(VfsPath::Create("project", taken).value_or(VfsPath()), stranger).has_value());
			const Json second = CallOrFail(setup, "foliage.edit", MakeEditParams(copse, place, "Place"));
			CHECK(second["path"] == Json(std::format("Assets/Terrain/Ground.{}-2.foliage", copse.ToString())));
			CHECK(ReadProjectBytes(editor, taken) == stranger);
			CHECK(ReadProjectBytes(editor, path) == bytes);
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3G): EditFoliage reads the Terrain's SplatMap2 beside its
		// SplatMap, so a layer that grows on terrain layer 5 alone (which only the second map weighs) fills where terrain.edit
		// painted it, and nowhere else.
		TEST_CASE("FoliageEditing: a Fill grows on the layers the terrain's second splat map weighs")
		{
			Test::AutomationFixture setup("FoliageSecondSplatMap");
			EditorContext& editor = setup.GetEditor();
			const UUID grove = CreateFoliage(setup, "Grove");
			const Json layers = Json::array({ Json::object(), Json::object(), Json::object(), Json::object(), Json::object(), Json::object() });
			const Json foliage{ { "Layers",
				Json::array({ Json{ { "Mesh", "engine://Meshes/Cube" }, { "Spacing", 2 }, { "Seed", 3 }, { "LayerDensities", Json::array({ 0, 0, 0, 0, 0, 1 }) } } }) } };
			CallOrFail(setup, "entity.update",
				Json{ { "entity", grove.ToString() }, { "components", Json{ { "Terrain", Json{ { "Layers", layers } } }, { "Foliage", foliage } } } });
			// Layer 5 painted over the terrain's +X half (local x from 16 m): the first paint makes both splat maps.
			const Json painted = CallOrFail(setup, "terrain.edit",
				Json{ { "entity", grove.ToString() }, { "tool", "Paint" }, { "layer", 5 }, { "radius", 8 }, { "strength", 1 },
					{ "points", Json::array({ Json::array({ 10 + 2 * 24, 2, -6 + 2 * 8 }), Json::array({ 10 + 2 * 24, 2, -6 + 2 * 24 }) }) } });
			REQUIRE(painted["createdSplatMap2"] == Json(true));
			const FoliageStroke fill{ .Tool = FoliageTool::Fill, .Layer = 0, .Points = {}, .Radius = 4.0f, .Strength = 1.0f };
			const Result<FoliageEditResult> grown = EditFoliage(editor, editor.GetActiveSceneId(), grove, fill);
			REQUIRE_MESSAGE(grown.has_value(), grown.error().ToString());
			CHECK(grown->Instances > 0);
			const std::optional<Buffer> bytes = ReadProjectBytes(editor, grown->Path);
			REQUIRE(bytes.has_value());
			const Result<FoliageData> read = ReadFoliageSource(*bytes);
			REQUIRE(read.has_value());
			REQUIRE(read->Layers.size() == 1);
			for (const FoliageInstance& instance : read->Layers[0])
				CHECK(instance.Position.x > 15.0f);
		}
	}

}
