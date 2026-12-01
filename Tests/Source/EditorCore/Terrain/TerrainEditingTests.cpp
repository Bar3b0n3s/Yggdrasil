#include "TestsPCH.h"

#include "EditorCore/Terrain/TerrainEditing.h"

#include "EditorCore/Commands/CommandHistory.h"
#include "EditorCore/EditorActions.h"
#include "EditorCore/EditorContext.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/AutomationTestClient.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Terrain sculpting and painting (M26, C26.1, C-TERR-EDIT; Docs/Decisions/0037-m26-contract.md decision 23, stream T-E): the
// brush's pure rules, and the edit's round trip: a stroke through EditTerrain, through terrain.edit as the editor's terrain
// brush queues it (EditorActions, the user's origin) and through terrain.edit from an agent writes the same bytes, and one
// undo restores them.

namespace Engine {

	namespace {

		// A 9 x 9 flat terrain over 8 x 8 metres, 65535 samples = 8 metres (a sample per 8 / 65535 m).
		constexpr TerrainExtent Extent{ .Size = glm::vec2(8.0f), .HeightScale = 8.0f };

		TerrainStroke MakeStroke(TerrainTool tool)
		{
			TerrainStroke stroke;
			stroke.Tool = tool;
			stroke.Points = { glm::vec2(4.0f, 4.0f) };
			stroke.Radius = 2.0f;
			stroke.Strength = 1.0f;
			return stroke;
		}

		constexpr std::string_view GroundPath = "Assets/Terrain/Ground.heightfield";

		Json CallOrFail(Test::AutomationFixture& setup, std::string_view method, const Json& params)
		{
			Result<Json> result = setup.Call(method, params);
			INFO(std::string(method));
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			return std::move(*result);
		}

		// The project file `relative`'s bytes, or nullopt when it does not exist.
		std::optional<Buffer> ReadProjectBytes(EditorContext& editor, std::string_view relative)
		{
			const VfsPath path = VfsPath::Create("project", relative).value_or(VfsPath());
			Result<Buffer> bytes = editor.GetVfs().ReadFile(path);
			if (!bytes.has_value())
				return std::nullopt;
			return std::move(*bytes);
		}

		// A project with Assets/Terrain/Ground.heightfield (129 x 129, flat) and the entity "Terrain" holding it over 32 x 32
		// metres at a translated, scaled transform whose inverse is exact (the method takes world points back to local ones
		// bit for bit). Returns the entity's id.
		UUID CreateTerrain(Test::AutomationFixture& setup, std::string_view name = "Terrain")
		{
			if (!ReadProjectBytes(setup.GetEditor(), GroundPath).has_value())
				CallOrFail(setup, "asset.create", Json{ { "type", "Heightfield" }, { "path", std::string(GroundPath) } });
			const Json components{ { "Transform", Json{ { "Translation", Json::array({ 10, 2, -6 }) }, { "Scale", Json::array({ 2, 1, 2 }) } } },
				{ "Terrain", Json{ { "Heightfield", std::string(GroundPath) }, { "Size", Json::array({ 32, 32 }) }, { "HeightScale", 8 } } } };
			const Json created = CallOrFail(setup, "entity.create", Json{ { "name", std::string(name) }, { "components", components } });
			const Result<UUID> id = JsonReader(created["entity"]["id"]).ReadUUID();
			REQUIRE(id.has_value());
			return *id;
		}

		// terrain.edit's params for `stroke` on `entity`, its local points taken to world space by CreateTerrain's transform.
		Json MakeEditParams(UUID entity, const TerrainStroke& stroke, std::string_view tool)
		{
			Json points = Json::array();
			for (const glm::vec2 point : stroke.Points)
				points.push_back(Json::array({ 10.0f + 2.0f * point.x, 2.5f, -6.0f + 2.0f * point.y }));
			return Json{ { "entity", entity.ToString() }, { "tool", std::string(tool) }, { "points", std::move(points) }, { "radius", stroke.Radius },
				{ "strength", stroke.Strength }, { "layer", stroke.Layer } };
		}

		Result<Json> CompleteAction(EditorActions& actions, std::string_view method, const Json& params)
		{
			ENGINE_TRY_ASSIGN(const uint64_t ticket, actions.Submit(method, params));
			actions.Pump();
			ENGINE_TRY_ASSIGN(std::optional<Result<Json>> completion, actions.TakeResult(ticket));
			REQUIRE(completion.has_value());
			return std::move(*completion);
		}

		const TerrainComponent& GetTerrain(EditorContext& editor, UUID entity)
		{
			const Entity found = editor.GetScene().FindEntityByID(entity);
			REQUIRE(found.IsValid());
			return found.GetComponent<TerrainComponent>();
		}

		// M54: the RGBA8 texels of the project's PNG `relative`.
		TerrainSplatImage ReadSplatImage(EditorContext& editor, std::string_view relative)
		{
			const std::optional<Buffer> bytes = ReadProjectBytes(editor, relative);
			REQUIRE(bytes.has_value());
			const Result<Image> image = DecodePng(*bytes);
			REQUIRE(image.has_value());
			TerrainSplatImage splat{ .Width = image->Width, .Height = image->Height, .Texels = {} };
			for (const std::byte value : image->Pixels)
				splat.Texels.push_back(static_cast<uint8_t>(value));
			return splat;
		}

		// M54: the sum of texel `texel`'s weights in `first` and, when it holds texels, `second`.
		uint32_t SumWeights(const TerrainSplatImage& first, const TerrainSplatImage& second, size_t texel)
		{
			uint32_t sum = 0;
			for (size_t channel = 0; channel < 4; ++channel)
			{
				sum += first.Texels[texel * 4 + channel];
				sum += second.Texels.empty() ? 0U : second.Texels[texel * 4 + channel];
			}
			return sum;
		}

		// M54: a 6 x 6 splat map of mixed weights, each texel's four summing to 255.
		TerrainSplatImage MakeMixedSplat()
		{
			TerrainSplatImage splat{ .Width = 6, .Height = 6, .Texels = {} };
			for (uint32_t texel = 0; texel < 36; ++texel)
			{
				const uint32_t red = (texel * 53) % 120;
				const uint32_t green = (texel * 29) % 90;
				const uint32_t blue = (texel * 17) % 45;
				splat.Texels.insert(splat.Texels.end(),
					{ static_cast<uint8_t>(red), static_cast<uint8_t>(green), static_cast<uint8_t>(blue), static_cast<uint8_t>(255 - red - green - blue) });
			}
			return splat;
		}

	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("TerrainEditing: a Raise dab lifts the samples under the brush by its falloff and leaves the rest")
		{
			HeightfieldData heightfield = MakeFlatHeightfield(9);
			ApplyTerrainSculpt(heightfield, Extent, MakeStroke(TerrainTool::Raise));
			// The centre sample (4, 4) rises by Strength * w(0) = 1 metre: 65535 / 8 samples, rounded.
			CHECK(heightfield.Heights[4 + 9 * 4] == 8192);
			// One metre off the centre, w = (1 - (1 / 2)^2)^2 = 0.5625: 0.5625 metres.
			CHECK(heightfield.Heights[5 + 9 * 4] == 4608);
			// Beyond the radius nothing changes.
			CHECK(heightfield.Heights[7 + 9 * 4] == 0);
			CHECK(heightfield.Heights[0] == 0);
			// Lower undoes Raise exactly, and a second application of the same stroke gives the same bytes.
			HeightfieldData again = heightfield;
			ApplyTerrainSculpt(heightfield, Extent, MakeStroke(TerrainTool::Lower));
			CHECK(heightfield.Heights == MakeFlatHeightfield(9).Heights);
			ApplyTerrainSculpt(again, Extent, MakeStroke(TerrainTool::Lower));
			CHECK(again.Heights == heightfield.Heights);
		}

		TEST_CASE("TerrainEditing: Flatten and Smooth move samples towards their targets, never past them")
		{
			HeightfieldData heightfield = MakeFlatHeightfield(9);
			TerrainStroke flatten = MakeStroke(TerrainTool::Flatten);
			flatten.Height = 2.0f;
			ApplyTerrainSculpt(heightfield, Extent, flatten);
			CHECK(heightfield.Heights[4 + 9 * 4] == 16384);
			CHECK(heightfield.Heights[5 + 9 * 4] < 16384);
			ApplyTerrainSculpt(heightfield, Extent, MakeStroke(TerrainTool::Smooth));
			CHECK(heightfield.Heights[4 + 9 * 4] < 16384);
			CHECK(heightfield.Heights[4 + 9 * 4] > 0);
		}

		TEST_CASE("TerrainEditing: a Paint dab raises its layer's weight and keeps every texel's weights summing to 255")
		{
			TerrainSplatImage splat;
			splat.Width = 8;
			splat.Height = 8;
			for (uint32_t texel = 0; texel < 64; ++texel)
				splat.Texels.insert(splat.Texels.end(), { 255, 0, 0, 0 });
			TerrainStroke paint = MakeStroke(TerrainTool::Paint);
			paint.Layer = 2;
			paint.Strength = 0.5f;
			TerrainSplatImage noSecondMap; // M54: a terrain without a second splat map
			ApplyTerrainPaint(splat, noSecondMap, Extent, paint);
			// Texel (3, 3) covers (3.5, 3.5): inside the brush, so blue rose and red fell.
			const size_t centre = (3 + 8 * 3) * 4;
			CHECK(splat.Texels[centre + 2] > 0);
			CHECK(splat.Texels[centre + 0] < 255);
			for (size_t texel = 0; texel < 64; ++texel)
			{
				CAPTURE(texel);
				const uint32_t sum = uint32_t{ splat.Texels[texel * 4] } + splat.Texels[texel * 4 + 1] + splat.Texels[texel * 4 + 2] + splat.Texels[texel * 4 + 3];
				CHECK(sum == 255);
			}
			// A corner texel lies outside the brush.
			CHECK(splat.Texels[0] == 255);
		}

		TEST_CASE("TerrainEditing: Smooth means each sample's neighbours as the previous dab left them, and Paint rescales the other weights by their shares")
		{
			// A single raised sample: a Smooth dab at full strength over it gives the centre the mean of its 3 x 3 neighbourhood
			// as the dab found it, (9 * 0 + 9000) / 9 = 1000, and each direct neighbour inside the brush its own mean,
			// 9000 / 9 * w, never the centre's new value.
			HeightfieldData spike = MakeFlatHeightfield(9);
			spike.Heights[4 + 9 * 4] = 9000;
			TerrainStroke smooth = MakeStroke(TerrainTool::Smooth);
			smooth.Radius = 1.5f;
			ApplyTerrainSculpt(spike, Extent, smooth);
			CHECK(spike.Heights[4 + 9 * 4] == 1000);
			// (5, 4) is 1 m off the centre: w = (1 - 1 / 2.25)^2, so it moves w * 1000 towards its mean 1000.
			CHECK(spike.Heights[5 + 9 * 4] == 309);
			CHECK(spike.Heights[6 + 9 * 4] == 0);

			// Paint keeps the others' proportions: (100, 50, 105, 0) painting layer 3 at full strength and weight 1 takes the
			// whole sum; at half it takes 128 (0 + 0.5 * 255, ties to even), the rest 127 split 100 : 50 : 105 by largest
			// remainders: 49.8, 24.9 and 52.3 become 50, 25 and 52.
			TerrainSplatImage splat;
			splat.Width = 1;
			splat.Height = 1;
			splat.Texels = { 100, 50, 105, 0 };
			TerrainStroke paint = MakeStroke(TerrainTool::Paint);
			paint.Points = { glm::vec2(4.0f, 4.0f) };
			paint.Layer = 3;
			paint.Strength = 0.5f;
			TerrainSplatImage noSecondMap; // M54: a terrain without a second splat map
			ApplyTerrainPaint(splat, noSecondMap, Extent, paint);
			CHECK(splat.Texels == std::vector<uint8_t>{ 50, 25, 52, 128 });
			// A texel whose other weights are all 0 gives the painted layer the whole sum.
			splat.Texels = { 0, 0, 0, 0 };
			paint.Layer = 1;
			paint.Strength = 0.1f;
			ApplyTerrainPaint(splat, noSecondMap, Extent, paint);
			CHECK(splat.Texels == std::vector<uint8_t>{ 0, 255, 0, 0 });
		}

		TEST_CASE("TerrainEditing: a stroke through terrain.edit writes the bytes the editor's tool writes, and undo restores them")
		{
			Test::AutomationFixture setup("TerrainEditRoundTrip");
			EditorContext& editor = setup.GetEditor();
			const UUID terrain = CreateTerrain(setup);
			const std::optional<Buffer> original = ReadProjectBytes(editor, GroundPath);
			REQUIRE(original.has_value());
			EditorActions actions(editor, setup.GetClient().GetServer());

			TerrainStroke sculpt;
			sculpt.Tool = TerrainTool::Raise;
			sculpt.Points = { glm::vec2(8.0f, 8.0f), glm::vec2(9.0f, 8.5f), glm::vec2(10.0f, 9.0f) };
			sculpt.Radius = 3.0f;
			sculpt.Strength = 0.75f;

			// EditTerrain, the one implementation, with the stroke's local points: one "Sculpt Terrain" step.
			const size_t history = editor.GetHistory().GetUndoCount();
			const Result<TerrainEditResult> direct = EditTerrain(editor, editor.GetActiveSceneId(), terrain, sculpt);
			REQUIRE_MESSAGE(direct.has_value(), direct.error().ToString());
			CHECK(direct->Path == GroundPath);
			CHECK_FALSE(direct->CreatedSplatMap);
			CHECK(direct->Changed > 0);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Sculpt Terrain");
			const std::optional<Buffer> sculpted = ReadProjectBytes(editor, GroundPath);
			REQUIRE(sculpted.has_value());
			CHECK(*sculpted != *original);
			// The reimport published the new samples at once.
			EditorAssetManager& assets = editor.GetAssets();
			const AssetHandle ground = GetTerrain(editor, terrain).Heightfield.GetHandle();
			const Result<AssetRef<Asset>> loaded = assets.Load(ground);
			REQUIRE(loaded.has_value());
			const Result<HeightfieldData> expected = ReadHeightfieldSource(*sculpted);
			REQUIRE(expected.has_value());
			CHECK(AssetCast<HeightfieldData>(*loaded)->Heights == expected->Heights);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, GroundPath) == original);

			// The editor's terrain brush queues terrain.edit with the world points it picked (the user's origin), and an agent
			// calls it: both write EditTerrain's bytes, each one step that one undo takes back.
			const Json params = MakeEditParams(terrain, sculpt, "Raise");
			const Result<Json> fromEditor = CompleteAction(actions, "terrain.edit", params);
			REQUIRE_MESSAGE(fromEditor.has_value(), fromEditor.error().ToString());
			CHECK((*fromEditor)["changed"] == Json(direct->Changed));
			CHECK(ReadProjectBytes(editor, GroundPath) == sculpted);
			CHECK(editor.GetHistory().GetEntries(1).front().Origin == CommandOrigin::User);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, GroundPath) == original);
			const Json fromAgent = CallOrFail(setup, "terrain.edit", params);
			CHECK(fromAgent["path"] == Json(std::string(GroundPath)));
			CHECK(fromAgent["entity"]["id"] == Json(terrain.ToString()));
			CHECK(ReadProjectBytes(editor, GroundPath) == sculpted);
			CHECK(editor.GetHistory().GetEntries(1).front().Origin == CommandOrigin::Agent);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, GroundPath) == original);

			// A first paint makes the splat map beside the heightfield, named after the entity, and assigns it in the same step;
			// the editor's stroke and the agent's write the same bytes, and undo removes the map and clears the assignment.
			TerrainStroke paint;
			paint.Tool = TerrainTool::Paint;
			paint.Points = { glm::vec2(16.0f, 16.0f), glm::vec2(18.0f, 16.0f) };
			paint.Radius = 6.0f;
			paint.Strength = 0.5f;
			paint.Layer = 1;
			const std::string splatPath = std::format("Assets/Terrain/Ground.{}.splat.png", terrain.ToString());
			const Result<TerrainEditResult> painted = EditTerrain(editor, editor.GetActiveSceneId(), terrain, paint);
			REQUIRE_MESSAGE(painted.has_value(), painted.error().ToString());
			CHECK(painted->Path == splatPath);
			CHECK(painted->CreatedSplatMap);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Paint Terrain");
			const std::optional<Buffer> splat = ReadProjectBytes(editor, splatPath);
			REQUIRE(splat.has_value());
			const Result<Image> image = DecodePng(*splat);
			REQUIRE(image.has_value());
			CHECK(image->Width == 128);
			CHECK(image->Height == 128);
			CHECK(GetTerrain(editor, terrain).SplatMap.GetHandle() == assets.Resolve(splatPath));
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK_FALSE(ReadProjectBytes(editor, splatPath).has_value());
			CHECK_FALSE(ReadProjectBytes(editor, splatPath + ".meta").has_value());
			CHECK_FALSE(GetTerrain(editor, terrain).SplatMap.GetHandle().IsValid());
			const Result<Json> paintedInEditor = CompleteAction(actions, "terrain.edit", MakeEditParams(terrain, paint, "Paint"));
			REQUIRE_MESSAGE(paintedInEditor.has_value(), paintedInEditor.error().ToString());
			CHECK((*paintedInEditor)["createdSplatMap"] == Json(true));
			CHECK(ReadProjectBytes(editor, splatPath) == splat);
			CallOrFail(setup, "edit.undo", Json::object());
			const Json paintedByAgent = CallOrFail(setup, "terrain.edit", MakeEditParams(terrain, paint, "Paint"));
			CHECK(paintedByAgent["path"] == Json(splatPath));
			CHECK(ReadProjectBytes(editor, splatPath) == splat);

			// A second paint rewrites the existing map in place, one step, which undo restores to the first paint's bytes.
			const Json again = CallOrFail(setup, "terrain.edit", MakeEditParams(terrain, paint, "Paint"));
			CHECK(again["createdSplatMap"] == Json(false));
			CHECK(JsonReader(again["changed"]).ReadUInt32().value_or(0) > 0);
			CHECK(ReadProjectBytes(editor, splatPath) != splat);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, splatPath) == splat);
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3C): a Hole dab marks every sample strictly within its
		// radius (where the falloff is above 0) and a Fill dab clears them, whatever Strength, the heights untouched; a
		// heightfield left without a hole drops its flags, so its source is version 1 again. Through EditTerrain each stroke is one
		// "Sculpt Terrain" step whose undo restores the source's bytes.
		TEST_CASE("TerrainEditing: Hole and Fill dabs mark and clear the samples under the brush in one undo step")
		{
			HeightfieldData heightfield = MakeFlatHeightfield(9, 1000);
			TerrainStroke hole = MakeStroke(TerrainTool::Hole);
			hole.Radius = 1.5f;
			hole.Strength = 0.0f;
			ApplyTerrainSculpt(heightfield, Extent, hole);
			REQUIRE(heightfield.Holes.size() == 81);
			// One metre a cell: the samples strictly within 1.5 m of (4, 4) are its 3 x 3 block (the corners 1.41 m away); (2, 4) is
			// 2 m away.
			uint32_t marked = 0;
			for (uint32_t z = 0; z < 9; ++z)
			{
				for (uint32_t x = 0; x < 9; ++x)
				{
					const float dx = static_cast<float>(x) - 4.0f;
					const float dz = static_cast<float>(z) - 4.0f;
					CAPTURE(x);
					CAPTURE(z);
					CHECK(IsHeightfieldHole(heightfield, x, z) == (dx * dx + dz * dz < 1.5f * 1.5f));
					marked += IsHeightfieldHole(heightfield, x, z) ? 1U : 0U;
				}
			}
			CHECK(marked == 9);
			CHECK(heightfield.Heights == MakeFlatHeightfield(9, 1000).Heights);
			// A smaller Fill dab clears the centre alone; a second one over the rest leaves no hole and no flags.
			TerrainStroke fill = MakeStroke(TerrainTool::Fill);
			fill.Radius = 0.5f;
			ApplyTerrainSculpt(heightfield, Extent, fill);
			CHECK_FALSE(IsHeightfieldHole(heightfield, 4, 4));
			CHECK(IsHeightfieldHole(heightfield, 5, 4));
			fill.Radius = 2.0f;
			ApplyTerrainSculpt(heightfield, Extent, fill);
			CHECK(heightfield.Holes.empty());
			// A Fill on a heightfield without holes changes nothing.
			ApplyTerrainSculpt(heightfield, Extent, fill);
			CHECK(heightfield.Holes.empty());

			// Through EditTerrain: one step, the source version 2 with the holes, and undo restores the version 1 bytes.
			Test::AutomationFixture setup("TerrainEditHoles");
			EditorContext& editor = setup.GetEditor();
			const UUID terrain = CreateTerrain(setup);
			const std::optional<Buffer> original = ReadProjectBytes(editor, GroundPath);
			REQUIRE(original.has_value());
			REQUIRE((*original)[4] == std::byte{ 1 });
			TerrainStroke cut;
			cut.Tool = TerrainTool::Hole;
			cut.Points = { glm::vec2(16.0f, 16.0f), glm::vec2(17.0f, 16.0f) };
			cut.Radius = 1.0f;
			const size_t history = editor.GetHistory().GetUndoCount();
			const Result<TerrainEditResult> cutResult = EditTerrain(editor, editor.GetActiveSceneId(), terrain, cut);
			REQUIRE_MESSAGE(cutResult.has_value(), cutResult.error().ToString());
			CHECK(cutResult->Path == GroundPath);
			CHECK(cutResult->Changed > 0);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Sculpt Terrain");
			const std::optional<Buffer> holed = ReadProjectBytes(editor, GroundPath);
			REQUIRE(holed.has_value());
			CHECK((*holed)[4] == std::byte{ 2 });
			const Result<HeightfieldData> holedData = ReadHeightfieldSource(*holed);
			REQUIRE(holedData.has_value());
			CHECK(HasHeightfieldHoles(*holedData));
			// The reimport published the holes at once.
			const Result<AssetRef<Asset>> loaded = editor.GetAssets().Load(GetTerrain(editor, terrain).Heightfield.GetHandle());
			REQUIRE(loaded.has_value());
			CHECK(AssetCast<HeightfieldData>(*loaded)->Holes == holedData->Holes);
			// Filling the same samples writes the version 1 source back, byte for byte, as another step.
			TerrainStroke refill = cut;
			refill.Tool = TerrainTool::Fill;
			const Result<TerrainEditResult> refilled = EditTerrain(editor, editor.GetActiveSceneId(), terrain, refill);
			REQUIRE_MESSAGE(refilled.has_value(), refilled.error().ToString());
			CHECK(refilled->Changed == cutResult->Changed);
			CHECK(ReadProjectBytes(editor, GroundPath) == original);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, GroundPath) == holed);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, GroundPath) == original);

			// terrain.edit's Hole, from the editor's brush and from an agent, writes EditTerrain's bytes.
			EditorActions actions(editor, setup.GetClient().GetServer());
			const Result<Json> fromEditor = CompleteAction(actions, "terrain.edit", MakeEditParams(terrain, cut, "Hole"));
			REQUIRE_MESSAGE(fromEditor.has_value(), fromEditor.error().ToString());
			CHECK((*fromEditor)["changed"] == Json(cutResult->Changed));
			CHECK(ReadProjectBytes(editor, GroundPath) == holed);
			CallOrFail(setup, "edit.undo", Json::object());
			const Json fromAgent = CallOrFail(setup, "terrain.edit", MakeEditParams(terrain, cut, "Hole"));
			CHECK(fromAgent["path"] == Json(std::string(GroundPath)));
			CHECK(ReadProjectBytes(editor, GroundPath) == holed);
			const Json filledByAgent = CallOrFail(setup, "terrain.edit", MakeEditParams(terrain, refill, "Fill"));
			CHECK(filledByAgent["changed"] == Json(cutResult->Changed));
			CHECK(ReadProjectBytes(editor, GroundPath) == original);
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3G): layers 4 to 7 live in the second splat map; a paint of
		// one moves the eight weights of a texel as the four-layer rule moves four, and the first paint of one makes SplatMap2
		// (and SplatMap, when the terrain has neither), both assigned in the same step.
		TEST_CASE("TerrainEditing: a Paint of a layer past 3 makes the second splat map and keeps the eight weights summing to 255")
		{
			// An 8 x 8 first map of layer 0 and a second map of zeros: a half-strength dab of layer 5 (the second map's green)
			// raises it under the brush and lowers layer 0, every texel's eight weights summing to 255.
			TerrainSplatImage first{ .Width = 8, .Height = 8, .Texels = {} };
			for (uint32_t texel = 0; texel < 64; ++texel)
				first.Texels.insert(first.Texels.end(), { 255, 0, 0, 0 });
			TerrainSplatImage second{ .Width = 8, .Height = 8, .Texels = std::vector<uint8_t>(256, 0) };
			TerrainStroke paint = MakeStroke(TerrainTool::Paint);
			paint.Layer = 5;
			paint.Strength = 0.5f;
			ApplyTerrainPaint(first, second, Extent, paint);
			const size_t centre = (3 + 8 * 3) * 4;
			CHECK(second.Texels[centre + 1] > 0);
			CHECK(first.Texels[centre] < 255);
			for (size_t texel = 0; texel < 64; ++texel)
			{
				CAPTURE(texel);
				CHECK(SumWeights(first, second, texel) == 255);
				CHECK(second.Texels[texel * 4] == 0);
			}
			CHECK(first.Texels[0] == 255);
			CHECK(second.Texels[1] == 0);

			// The eight weights keep their shares: (100, 50, 0, 0 | 0, 0, 105, 0) painting layer 7 at half strength gives it 128
			// and splits the rest 127 as the four-layer rule splits (100, 50, 105, 0) painting layer 3: 50, 25 and 52.
			first = TerrainSplatImage{ .Width = 1, .Height = 1, .Texels = { 100, 50, 0, 0 } };
			second = TerrainSplatImage{ .Width = 1, .Height = 1, .Texels = { 0, 0, 105, 0 } };
			paint.Points = { glm::vec2(4.0f, 4.0f) };
			paint.Layer = 7;
			ApplyTerrainPaint(first, second, Extent, paint);
			CHECK(first.Texels == std::vector<uint8_t>{ 50, 25, 0, 0 });
			CHECK(second.Texels == std::vector<uint8_t>{ 0, 0, 52, 128 });
			// A texel whose other seven weights are all 0 gives the painted layer the whole sum.
			first.Texels = { 0, 0, 0, 0 };
			second.Texels = { 0, 0, 0, 0 };
			paint.Layer = 4;
			paint.Strength = 0.1f;
			ApplyTerrainPaint(first, second, Extent, paint);
			CHECK(first.Texels == std::vector<uint8_t>{ 0, 0, 0, 0 });
			CHECK(second.Texels == std::vector<uint8_t>{ 255, 0, 0, 0 });

			// Through EditTerrain: the first paint of layer 5 on a terrain without splat maps makes both, named after the entity,
			// the second of the first's size, both data textures assigned in one "Paint Terrain" step.
			Test::AutomationFixture setup("TerrainEditSecondMap");
			EditorContext& editor = setup.GetEditor();
			const UUID terrain = CreateTerrain(setup);
			TerrainStroke stroke;
			stroke.Tool = TerrainTool::Paint;
			stroke.Points = { glm::vec2(16.0f, 16.0f), glm::vec2(18.0f, 16.0f) };
			stroke.Radius = 6.0f;
			stroke.Strength = 0.5f;
			stroke.Layer = 5;
			const std::string splatPath = std::format("Assets/Terrain/Ground.{}.splat.png", terrain.ToString());
			const std::string splat2Path = std::format("Assets/Terrain/Ground.{}.splat2.png", terrain.ToString());
			const size_t history = editor.GetHistory().GetUndoCount();
			const Result<TerrainEditResult> painted = EditTerrain(editor, editor.GetActiveSceneId(), terrain, stroke);
			REQUIRE_MESSAGE(painted.has_value(), painted.error().ToString());
			CHECK(painted->Path == splatPath);
			CHECK(painted->CreatedSplatMap);
			CHECK(painted->SplatMap2 == splat2Path);
			CHECK(painted->CreatedSplatMap2);
			CHECK(painted->Changed > 0);
			CHECK(editor.GetHistory().GetUndoCount() == history + 1);
			CHECK(editor.GetHistory().GetEntries(1).front().Label == "Paint Terrain");
			const TerrainSplatImage firstMap = ReadSplatImage(editor, splatPath);
			const TerrainSplatImage secondMap = ReadSplatImage(editor, splat2Path);
			CHECK(firstMap.Width == 128);
			CHECK(firstMap.Height == 128);
			CHECK(secondMap.Width == 128);
			CHECK(secondMap.Height == 128);
			uint32_t layer5 = 0;
			for (size_t texel = 0; texel < static_cast<size_t>(128) * 128; ++texel)
			{
				REQUIRE(SumWeights(firstMap, secondMap, texel) == 255);
				layer5 += secondMap.Texels[texel * 4 + 1] > 0 ? 1U : 0U;
			}
			CHECK(layer5 == painted->Changed);
			EditorAssetManager& assets = editor.GetAssets();
			CHECK(GetTerrain(editor, terrain).SplatMap.GetHandle() == assets.Resolve(splatPath));
			CHECK(GetTerrain(editor, terrain).SplatMap2.GetHandle() == assets.Resolve(splat2Path));
			const Json settings = CallOrFail(setup, "asset.getImportSettings", Json{ { "asset", splat2Path } })["settings"];
			CHECK(settings["Usage"] == Json("Linear"));
			CHECK(settings["Compression"] == Json("None"));
			const std::optional<Buffer> firstBytes = ReadProjectBytes(editor, splatPath);
			const std::optional<Buffer> secondBytes = ReadProjectBytes(editor, splat2Path);

			// A paint of layer 1 over the two maps rewrites both (layer 5's weight scales down with the others), one step that
			// undo restores.
			TerrainStroke lower = stroke;
			lower.Layer = 1;
			const Result<TerrainEditResult> again = EditTerrain(editor, editor.GetActiveSceneId(), terrain, lower);
			REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
			CHECK(again->Path == splatPath);
			CHECK_FALSE(again->CreatedSplatMap);
			CHECK(again->SplatMap2 == splat2Path);
			CHECK_FALSE(again->CreatedSplatMap2);
			CHECK(ReadProjectBytes(editor, splatPath) != firstBytes);
			CHECK(ReadProjectBytes(editor, splat2Path) != secondBytes);
			const TerrainSplatImage firstAgain = ReadSplatImage(editor, splatPath);
			const TerrainSplatImage secondAgain = ReadSplatImage(editor, splat2Path);
			for (size_t texel = 0; texel < static_cast<size_t>(128) * 128; ++texel)
				REQUIRE(SumWeights(firstAgain, secondAgain, texel) == 255);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(ReadProjectBytes(editor, splatPath) == firstBytes);
			CHECK(ReadProjectBytes(editor, splat2Path) == secondBytes);
			// Undoing the first paint removes both maps and clears both fields.
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK_FALSE(ReadProjectBytes(editor, splatPath).has_value());
			CHECK_FALSE(ReadProjectBytes(editor, splat2Path).has_value());
			CHECK_FALSE(ReadProjectBytes(editor, splat2Path + ".meta").has_value());
			CHECK_FALSE(GetTerrain(editor, terrain).SplatMap.GetHandle().IsValid());
			CHECK_FALSE(GetTerrain(editor, terrain).SplatMap2.GetHandle().IsValid());

			// Raw RGBA8 PNG data textures of `width` x `height` texels, each `texel`, written and imported as splat maps are.
			const auto writeMap = [&setup, &editor](std::string_view path, uint32_t width, uint32_t height, const std::array<uint8_t, 4>& texel)
			{
				Result<Image> image = CreateImage(width, height, nvrhi::Format::RGBA8_UNORM);
				REQUIRE(image.has_value());
				for (size_t index = 0; index < image->Pixels.size(); ++index)
					image->Pixels[index] = std::byte{ texel[index % 4] };
				const Result<Buffer> png = EncodePng(*image);
				REQUIRE(png.has_value());
				REQUIRE(editor.WriteProjectFile(VfsPath::Create("project", path).value(), *png).has_value());
				CallOrFail(setup, "project.refreshAssets", Json::object());
				CallOrFail(setup, "asset.setImportSettings", Json{ { "asset", path }, { "settings", Json{ { "Usage", "Linear" }, { "Compression", "None" } } } });
			};
			const auto assign = [&setup, &terrain](const Json& maps)
			{
				CallOrFail(setup, "entity.update", Json{ { "entity", terrain.ToString() }, { "components", Json{ { "Terrain", maps } } } });
			};

			// The W54.3 review's finding 3: a four-layer terrain that has its SplatMap (64 x 64 texels of layer 1, not the
			// heightfield's 128 cells a side) and no SplatMap2 makes the second map alone, at the first map's size, at its
			// first paint of a layer from 4; undo removes it and restores the first map's bytes.
			writeMap("Assets/Terrain/Wide.png", 64, 64, { 0, 255, 0, 0 });
			assign(Json{ { "SplatMap", "Assets/Terrain/Wide.png" } });
			const AssetHandle wide = GetTerrain(editor, terrain).SplatMap.GetHandle();
			REQUIRE(wide.IsValid());
			const std::optional<Buffer> wideBytes = ReadProjectBytes(editor, "Assets/Terrain/Wide.png");
			TerrainStroke sixth = stroke;
			sixth.Layer = 6;
			const Result<TerrainEditResult> grown = EditTerrain(editor, editor.GetActiveSceneId(), terrain, sixth);
			REQUIRE_MESSAGE(grown.has_value(), grown.error().ToString());
			CHECK(grown->Path == "Assets/Terrain/Wide.png");
			CHECK_FALSE(grown->CreatedSplatMap);
			CHECK(grown->SplatMap2 == splat2Path);
			CHECK(grown->CreatedSplatMap2);
			CHECK(GetTerrain(editor, terrain).SplatMap.GetHandle() == wide);
			CHECK(GetTerrain(editor, terrain).SplatMap2.GetHandle() == assets.Resolve(splat2Path));
			const TerrainSplatImage wideMap = ReadSplatImage(editor, "Assets/Terrain/Wide.png");
			const TerrainSplatImage grownMap = ReadSplatImage(editor, splat2Path);
			CHECK(grownMap.Width == 64);
			CHECK(grownMap.Height == 64);
			uint32_t layer6 = 0;
			for (size_t texel = 0; texel < static_cast<size_t>(64) * 64; ++texel)
			{
				REQUIRE(SumWeights(wideMap, grownMap, texel) == 255);
				layer6 += grownMap.Texels[texel * 4 + 2] > 0 ? 1U : 0U;
			}
			CHECK(layer6 > 0);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK_FALSE(ReadProjectBytes(editor, splat2Path).has_value());
			CHECK_FALSE(ReadProjectBytes(editor, splat2Path + ".meta").has_value());
			CHECK_FALSE(GetTerrain(editor, terrain).SplatMap2.GetHandle().IsValid());
			CHECK(GetTerrain(editor, terrain).SplatMap.GetHandle() == wide);
			CHECK(ReadProjectBytes(editor, "Assets/Terrain/Wide.png") == wideBytes);

			// The W54.3 review's finding 4: a SplatMap2 without a SplatMap weighs nothing, and a paint would make a first map
			// of layer 0 beside its weights (every texel outside the stroke summing past 255): refused, writing nothing.
			writeMap("Assets/Terrain/Second.png", 128, 128, { 0, 255, 0, 0 });
			assign(Json{ { "SplatMap", nullptr }, { "SplatMap2", "Assets/Terrain/Second.png" } });
			const std::optional<Buffer> secondOnly = ReadProjectBytes(editor, "Assets/Terrain/Second.png");
			size_t before = editor.GetHistory().GetUndoCount();
			for (const uint32_t layer : { 1U, 5U })
			{
				CAPTURE(layer);
				TerrainStroke lone = stroke;
				lone.Layer = layer;
				const Result<TerrainEditResult> refused = EditTerrain(editor, editor.GetActiveSceneId(), terrain, lone);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(editor.GetHistory().GetUndoCount() == before);
				CHECK_FALSE(ReadProjectBytes(editor, splatPath).has_value());
				CHECK(ReadProjectBytes(editor, "Assets/Terrain/Second.png") == secondOnly);
				CHECK_FALSE(GetTerrain(editor, terrain).SplatMap.GetHandle().IsValid());
			}

			// A SplatMap2 of another size than the first map's is refused, writing nothing.
			writeMap("Assets/Terrain/First.png", 128, 128, { 255, 0, 0, 0 });
			writeMap("Assets/Terrain/Small.png", 4, 4, { 0, 0, 0, 0 });
			assign(Json{ { "SplatMap", "Assets/Terrain/First.png" }, { "SplatMap2", "Assets/Terrain/Small.png" } });
			const std::optional<Buffer> firstOnly = ReadProjectBytes(editor, "Assets/Terrain/First.png");
			before = editor.GetHistory().GetUndoCount();
			const Result<TerrainEditResult> refused = EditTerrain(editor, editor.GetActiveSceneId(), terrain, stroke);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(editor.GetHistory().GetUndoCount() == before);
			CHECK(ReadProjectBytes(editor, "Assets/Terrain/First.png") == firstOnly);
		}

		// M54 (decision 3G): a stroke of a layer below 4 on a terrain without SplatMap2 paints the first map alone, byte for byte as
		// before M54. The bytes below are the four-layer rule's before M54 (two strokes over a 6 x 6 map of mixed weights); the
		// eight-layer rule over a second map of zeros gives the same first map and leaves the second map's zeros.
		TEST_CASE("TerrainEditing: a Paint on a terrain without a second splat map writes the four-layer bytes")
		{
			TerrainStroke paint;
			paint.Tool = TerrainTool::Paint;
			paint.Points = { glm::vec2(2.5f, 3.0f), glm::vec2(5.0f, 5.5f) };
			paint.Radius = 2.5f;
			paint.Strength = 0.6f;
			paint.Layer = 2;
			TerrainStroke again;
			again.Tool = TerrainTool::Paint;
			again.Points = { glm::vec2(4.0f, 4.0f) };
			again.Radius = 3.0f;
			again.Strength = 0.3f;
			again.Layer = 0;
			const std::vector<uint8_t> expected = {
				0, 0, 0, 255, 53, 29, 18, 155, 106, 58, 34, 57, 39, 87, 6, 123, 92, 26, 23, 114, 25, 55, 40, 135,
				74, 79, 25, 77, 8, 14, 116, 117, 60, 32, 76, 87, 127, 75, 17, 36, 51, 20, 35, 149, 103, 49, 7, 96,
				32, 69, 51, 103, 58, 8, 143, 46, 71, 19, 93, 72, 116, 53, 33, 53, 27, 13, 3, 212, 61, 43, 19, 132,
				114, 72, 36, 33, 57, 8, 43, 147, 121, 23, 58, 53, 76, 29, 105, 45, 74, 5, 84, 92, 19, 37, 31, 168,
				72, 66, 3, 114, 6, 5, 20, 224, 65, 26, 66, 98, 68, 27, 129, 31, 28, 1, 113, 113, 96, 31, 44, 84,
				30, 60, 15, 150, 83, 89, 32, 51, 16, 28, 4, 207, 61, 50, 49, 95, 2, 81, 50, 122, 55, 25, 10, 165
			};
			TerrainSplatImage fourLayers = MakeMixedSplat();
			TerrainSplatImage noSecondMap;
			ApplyTerrainPaint(fourLayers, noSecondMap, Extent, paint);
			ApplyTerrainPaint(fourLayers, noSecondMap, Extent, again);
			CHECK(fourLayers.Texels == expected);
			CHECK(noSecondMap.Texels.empty());
			TerrainSplatImage eightLayers = MakeMixedSplat();
			TerrainSplatImage zeros{ .Width = 6, .Height = 6, .Texels = std::vector<uint8_t>(144, 0) };
			ApplyTerrainPaint(eightLayers, zeros, Extent, paint);
			ApplyTerrainPaint(eightLayers, zeros, Extent, again);
			CHECK(eightLayers.Texels == expected);
			CHECK(zeros.Texels == std::vector<uint8_t>(144, 0));

			// Through EditTerrain: a paint of layer 2, then of layer 3, on a terrain without SplatMap2 writes the first map alone and
			// makes no second one.
			Test::AutomationFixture setup("TerrainEditFourLayers");
			EditorContext& editor = setup.GetEditor();
			const UUID terrain = CreateTerrain(setup);
			TerrainStroke stroke;
			stroke.Tool = TerrainTool::Paint;
			stroke.Points = { glm::vec2(16.0f, 16.0f) };
			stroke.Radius = 6.0f;
			stroke.Strength = 0.5f;
			stroke.Layer = 2;
			for (const uint32_t layer : { 2U, 3U })
			{
				CAPTURE(layer);
				stroke.Layer = layer;
				const Result<TerrainEditResult> painted = EditTerrain(editor, editor.GetActiveSceneId(), terrain, stroke);
				REQUIRE_MESSAGE(painted.has_value(), painted.error().ToString());
				CHECK(painted->Path == std::format("Assets/Terrain/Ground.{}.splat.png", terrain.ToString()));
				CHECK(painted->Changed > 0);
				CHECK(painted->SplatMap2.empty());
				CHECK_FALSE(painted->CreatedSplatMap2);
				CHECK_FALSE(ReadProjectBytes(editor, std::format("Assets/Terrain/Ground.{}.splat2.png", terrain.ToString())).has_value());
				CHECK_FALSE(GetTerrain(editor, terrain).SplatMap2.GetHandle().IsValid());
			}
		}

		TEST_CASE("TerrainEditing: a first paint never overwrites a file at its splat map's name, and two terrains on one heightfield paint maps of their own")
		{
			Test::AutomationFixture setup("TerrainEditSplatNames");
			EditorContext& editor = setup.GetEditor();
			const UUID first = CreateTerrain(setup, "First");
			const UUID second = CreateTerrain(setup, "Second");
			// A file already at the first terrain's name (a scene copied with its ids painted it): the paint takes "-2".
			const std::string taken = std::format("Assets/Terrain/Ground.{}.splat.png", first.ToString());
			const Result<Image> pixel = CreateImage(1, 1, nvrhi::Format::RGBA8_UNORM);
			REQUIRE(pixel.has_value());
			const Result<Buffer> placeholder = EncodePng(*pixel);
			REQUIRE(placeholder.has_value());
			REQUIRE(editor.WriteProjectFile(VfsPath::Create("project", taken).value(), *placeholder).has_value());
			TerrainStroke paint;
			paint.Tool = TerrainTool::Paint;
			paint.Points = { glm::vec2(4.0f, 4.0f) };
			paint.Radius = 3.0f;
			paint.Layer = 2;
			const Result<TerrainEditResult> firstPainted = EditTerrain(editor, editor.GetActiveSceneId(), first, paint);
			REQUIRE_MESSAGE(firstPainted.has_value(), firstPainted.error().ToString());
			CHECK(firstPainted->Path == std::format("Assets/Terrain/Ground.{}-2.splat.png", first.ToString()));
			CHECK(ReadProjectBytes(editor, taken) == *placeholder);
			CHECK(firstPainted->Changed > 0);
			const Result<TerrainEditResult> secondPainted = EditTerrain(editor, editor.GetActiveSceneId(), second, paint);
			REQUIRE_MESSAGE(secondPainted.has_value(), secondPainted.error().ToString());
			CHECK(secondPainted->Path == std::format("Assets/Terrain/Ground.{}.splat.png", second.ToString()));
			CHECK(GetTerrain(editor, first).SplatMap.GetHandle() != GetTerrain(editor, second).SplatMap.GetHandle());
			// The new maps are data textures: Usage Linear and Compression None.
			const Json settings = CallOrFail(setup, "asset.getImportSettings", Json{ { "asset", secondPainted->Path } })["settings"];
			CHECK(settings["Usage"] == Json("Linear"));
			CHECK(settings["Compression"] == Json("None"));
		}
	}

}
