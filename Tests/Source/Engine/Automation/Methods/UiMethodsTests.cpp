#include "TestsPCH.h"

#include "Engine/Automation/Methods/UiMethods.h"

#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FontData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Renderer/TextMeasurement.h"
#include "Engine/Renderer/UiDrawList.h"
#include "Engine/Renderer/UiPass.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/UiExtraction.h"
#include "Engine/Scene/UiLayout.h"
#include "Engine/Scene/UiSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/AutomationTestClient.h"
#include "Support/TestData.h"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// ui.tree (M22, C22.1, R-UI-AUTO; Docs/Decisions/0033-m22-contract.md decision 8), in process through the editor's
// AutomationFixture (§15.2); the Runtime's answer is tested against an exported build in Tests/Automation/test_ui.py
// (UiTreeTests.test_ui_tree_works_in_the_runtime).

namespace Engine {

	namespace {

		Json ParseUiMethodJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		// A canvas at two scene pixels per unit, sorted 3, with a panel (an image) and a label (a text) inside it.
		void CreateUi(Test::AutomationFixture& setup)
		{
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{"ScaleFactor":2,"SortOrder":3}}}},
				{"method":"entity.create","params":{"name":"Panel","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,5],"Size":[40,20]},"UiImage":{}}}},
				{"method":"entity.create","params":{"name":"Label","parent":{"$ref":"1.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[1,1],"Size":[0,0]},"UiText":{"Text":"Score"}}}}]})"))
					.has_value());
		}

		// The rectangle of the element `name` in ui.tree's JSON entries `elements`, or null.
		Json FindUiTreeRect(const Json& elements, std::string_view name)
		{
			for (const Json& element : elements)
			{
				if (element["name"] == Json(name))
					return element["rect"];
			}
			return Json();
		}

		// `text` split at its line feeds (the last line's feed ends it, so no empty line follows).
		std::vector<std::string> SplitUiOutline(std::string_view text)
		{
			std::vector<std::string> lines;
			size_t start = 0;
			while (start < text.size())
			{
				const size_t end = text.find('\n', start);
				lines.emplace_back(text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
				if (end == std::string_view::npos)
					break;
				start = end + 1;
			}
			return lines;
		}

		// The Ui pass's text alignment of a draw item's horizontal alignment (the Ui pass's own mapping: start, centre, end, and
		// M38's paragraph start and end).
		RenderTextAlignment ToUiPassTextAlignment(UiDrawAlignment alignment)
		{
			switch (alignment)
			{
				case UiDrawAlignment::Start:          return RenderTextAlignment::Left;
				case UiDrawAlignment::Center:         return RenderTextAlignment::Center;
				case UiDrawAlignment::End:            return RenderTextAlignment::Right;
				case UiDrawAlignment::ParagraphStart: return RenderTextAlignment::Start;
				case UiDrawAlignment::ParagraphEnd:   return RenderTextAlignment::End;
			}
			return RenderTextAlignment::Left;
		}

		// Where the Ui pass lays the text draw item `item` out, from what it actually draws.
		struct UiPassTextBox
		{
			glm::vec2 Min = glm::vec2(0.0f);
			glm::vec2 Max = glm::vec2(0.0f);
			bool FallbackGlyph = false; // a glyph is drawn by a later font of the text's chain
			bool Caret = false;         // the plan drew the item's caret
		};

		// The box of `item` as the Ui pass places it (the milestone review of M25's F02): PlanUiPass of the item alone puts each
		// glyph at the block's top-left corner plus its position in the item's measurement (MeasureText with BuildUiFontChain's
		// fonts at the item's size, line spacing, wrap, width and alignment), so the corner is each glyph's planned corner less
		// its measured one, the same for every glyph; the box runs from that corner plus the lines' leftmost pen start to their
		// rightmost advance end, and from the corner down by the block's height, as ui.tree's textBounds does. nullopt when the
		// plan draws no glyph.
		std::optional<UiPassTextBox> PlanUiPassTextBox(const UiDrawItem& item, AssetManager& assets)
		{
			UiDrawList single;
			single.Items.push_back(item);
			const UiPassPlan plan = PlanUiPass(single, assets);
			if (plan.Glyphs.empty())
				return std::nullopt;
			std::vector<AssetRef<FontData>> chain;
			std::vector<const FontData*> fonts;
			for (const AssetHandle handle : BuildUiFontChain(item.Font, assets))
			{
				chain.push_back(assets.GetOrPlaceholder<FontData>(handle));
				REQUIRE(chain.back() != nullptr);
				fonts.push_back(chain.back().get());
			}
			const TextMeasureOptions options{ .Size = item.FontSize,
				.LineSpacing = item.LineSpacing,
				.Wrap = item.Wrap ? TextWrap::Word : TextWrap::None,
				.MaxWidth = item.Max.x - item.Min.x,
				.Alignment = ToUiPassTextAlignment(item.HorizontalAlignment) };
			const TextMeasurement measured = MeasureText(fonts, item.Text, options);
			REQUIRE(measured.Glyphs.size() == plan.Glyphs.size());
			REQUIRE_FALSE(measured.Lines.empty());
			UiPassTextBox box;
			const glm::vec2 corner = plan.Glyphs.front().Min - measured.Glyphs.front().Min;
			for (size_t index = 0; index < plan.Glyphs.size(); ++index)
			{
				CAPTURE(index);
				CHECK(plan.Glyphs[index].Min.x == doctest::Approx(corner.x + measured.Glyphs[index].Min.x));
				CHECK(plan.Glyphs[index].Min.y == doctest::Approx(corner.y + measured.Glyphs[index].Min.y));
				box.FallbackGlyph = box.FallbackGlyph || measured.Glyphs[index].Font > 0;
			}
			float left = measured.Lines.front().Left;
			float right = left + measured.Lines.front().Width;
			for (const TextMeasuredLine& line : measured.Lines)
			{
				left = std::min(left, line.Left);
				right = std::max(right, line.Left + line.Width);
			}
			box.Min = corner + glm::vec2(left, 0.0f);
			box.Max = corner + glm::vec2(right, measured.Size.y);
			box.Caret = std::ranges::any_of(plan.Quads, [](const UiPassQuad& quad)
			{
				return !quad.Texture.IsValid();
			});
			return box;
		}

		// Checks that ui.tree's entries `elements` (format Json) report, for every text item of `list`, the box the Ui pass lays
		// it out in (PlanUiPassTextBox); returns the boxes by the entry's name.
		std::map<std::string, UiPassTextBox> CheckUiTreeTextBoxes(const Json& elements, const UiDrawList& list, AssetManager& assets)
		{
			std::map<std::string, UiPassTextBox> boxes;
			for (const UiDrawItem& item : list.Items)
			{
				if (item.Kind != UiDrawKind::Text)
					continue;
				const std::optional<UiPassTextBox> box = PlanUiPassTextBox(item, assets);
				REQUIRE(box.has_value());
				const auto entry = std::ranges::find_if(elements, [&item](const Json& element)
				{
					return element["id"] == Json(item.Entity.ToString());
				});
				REQUIRE(entry != elements.end());
				CAPTURE((*entry)["name"]);
				const Json& bounds = (*entry)["textBounds"];
				const auto read = [&bounds](std::string_view member)
				{
					return JsonReader(bounds[std::string(member)]).ReadFloat().value_or(-1.0f);
				};
				CHECK(read("x") == doctest::Approx(box->Min.x).epsilon(1e-5));
				CHECK(read("y") == doctest::Approx(box->Min.y).epsilon(1e-5));
				CHECK(read("width") == doctest::Approx(box->Max.x - box->Min.x).epsilon(1e-5));
				CHECK(read("height") == doctest::Approx(box->Max.y - box->Min.y).epsilon(1e-5));
				boxes[JsonReader((*entry)["name"]).ReadString().value_or(std::string())] = *box;
			}
			return boxes;
		}

	}

	TEST_SUITE("Automation")
	{
		TEST_CASE("UiMethods: ui.tree lists every canvas and element with its scene-pixel rectangle in draw order")
		{
			Test::AutomationFixture setup("UiTree");
			CreateUi(setup);
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			CHECK((*listed)["width"] == Json(200));
			CHECK((*listed)["height"] == Json(100));
			Json& elements = (*listed)["elements"];
			REQUIRE(elements.size() == 3);
			CHECK(elements[0]["name"] == Json("Hud"));
			CHECK(elements[0]["depth"] == Json(0));
			CHECK(elements[0]["rect"] == Json{ { "x", 0 }, { "y", 0 }, { "width", 200 }, { "height", 100 } });
			// A canvas reports its sort order and its scale (scene pixels per canvas unit); an element reports a sort order of 0
			// and its canvas's scale (M25's friction F11).
			CHECK(elements[0]["sortOrder"] == Json(3));
			CHECK(elements[0]["scale"] == Json(2));
			CHECK(elements[1]["sortOrder"] == Json(0));
			CHECK(elements[1]["scale"] == Json(2));
			CHECK(elements[2]["scale"] == Json(2));
			CHECK(elements[1]["name"] == Json("Panel"));
			CHECK(elements[1]["depth"] == Json(1));
			CHECK(elements[1]["rect"] == Json{ { "x", 20 }, { "y", 10 }, { "width", 80 }, { "height", 40 } });
			CHECK(elements[1]["components"] == Json::array({ "UiRect", "UiImage" }));
			CHECK(elements[1]["visible"] == Json(true));
			CHECK(elements[2]["name"] == Json("Label"));
			CHECK(elements[2]["parent"] == elements[1]["id"]);
			CHECK(elements[2]["text"] == Json("Score"));
			// The interaction members are W22.2's; W22.1 reports their defaults.
			CHECK(elements[2]["focused"] == Json(false));
			CHECK(elements[2]["widget"] == Json(""));

			// The text outline, laid out by default at the project's window size (the size of a deterministic session's view).
			Result<Json> text = setup.Call("ui.tree", Json::object());
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			const ProjectSettings& settings = setup.GetEditor().GetProject().GetSettings();
			CHECK((*text)["width"] == Json(settings.Window.Width));
			const std::string outline = JsonReader((*text)["text"]).ReadString().value_or(std::string());
			CHECK(outline.starts_with("Main.scene  rev "));
			CHECK(outline.contains("UiText(\"Score\")"));
			CHECK(outline.contains("(20,10 80x40)"));
		}

		// M22's landing (Docs/Decisions/0033-m22-contract.md decision 3, "Landing"): under M21's PixelPerfectCamera the game view
		// lays its UI out at the camera's reference resolution, so ui.tree's default layout of the edit scene is the one the
		// game view draws at the project's window size, not one at the window size itself; an explicit size is still the scene
		// resolution asked for.
		TEST_CASE("UiMethods: ui.tree lays the edit scene out at a PixelPerfectCamera's reference resolution by default")
		{
			Test::AutomationFixture setup("UiTreePixelPerfect");
			CreateUi(setup);
			REQUIRE(setup.Call("entity.create", ParseUiMethodJson(R"({"name":"Camera","components":{"Camera":{"Primary":true},
				"PixelPerfectCamera":{"ReferenceWidth":200,"ReferenceHeight":120,"PixelsPerUnit":16}}})"))
					.has_value());
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			CHECK((*listed)["width"] == Json(200));
			CHECK((*listed)["height"] == Json(120));
			CHECK(FindUiTreeRect((*listed)["elements"], "Hud") == Json{ { "x", 0 }, { "y", 0 }, { "width", 200 }, { "height", 120 } });
			Result<Json> sized = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 400 }, { "height", 240 } });
			REQUIRE_MESSAGE(sized.has_value(), sized.error().ToString());
			CHECK((*sized)["width"] == Json(400));
			CHECK(FindUiTreeRect((*sized)["elements"], "Hud") == Json{ { "x", 0 }, { "y", 0 }, { "width", 400 }, { "height", 240 } });
		}

		// Decision 8: the play scene's rectangles are the session's current layout (UiSystem::GetLayout), which W22.2's UiInput
		// hit-tests, not a layout made afresh: an edit of the play scene shows in ui.tree only once a step lays it out, while
		// ui.tree with an explicit size lays the scene as it is now out at once (the W22.1 review: a lockstep session's view
		// is the window size, so without the edit a fresh layout would give the same answer).
		TEST_CASE("UiMethods: ui.tree of the play scene reads the session's current layout")
		{
			Test::AutomationFixture setup("UiTreePlay");
			CreateUi(setup);
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }).has_value());
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 }, { "render", "none" } }).has_value());
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "target", "play" } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			// A lockstep session's view is the project's window size (GetDeterministicViewSize).
			const ProjectSettings& settings = setup.GetEditor().GetProject().GetSettings();
			CHECK((*listed)["width"] == Json(settings.Window.Width));
			CHECK((*listed)["height"] == Json(settings.Window.Height));
			CHECK((*listed)["elements"].size() == 3);
			const Json laidOut{ { "x", 20 }, { "y", 10 }, { "width", 80 }, { "height", 40 } };
			CHECK(FindUiTreeRect((*listed)["elements"], "Panel") == laidOut);

			// Move the panel in the play scene without stepping: the session's layout still holds the old rectangle.
			const Result<Json> moved = setup.Call("entity.update",
				ParseUiMethodJson(R"({"entity": "/Hud/Panel", "target": "play", "components": {"UiRect": {"AnchorMin": [0, 0], "AnchorMax": [0, 0],
					"Pivot": [0, 0], "Position": [30, 5], "Size": [40, 20]}}})"));
			REQUIRE_MESSAGE(moved.has_value(), moved.error().ToString());
			const Json movedRect{ { "x", 60 }, { "y", 10 }, { "width", 80 }, { "height", 40 } };
			listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "target", "play" } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			CHECK(FindUiTreeRect((*listed)["elements"], "Panel") == laidOut);
			// An explicit size lays the play scene out as it is now.
			const Result<Json> fresh = setup.Call("ui.tree",
				Json{ { "format", "Json" }, { "target", "play" }, { "width", settings.Window.Width }, { "height", settings.Window.Height } });
			REQUIRE_MESSAGE(fresh.has_value(), fresh.error().ToString());
			CHECK(FindUiTreeRect((*fresh)["elements"], "Panel") == movedRect);
			// The next step lays the moved panel out.
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 }, { "render", "none" } }).has_value());
			listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "target", "play" } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			CHECK(FindUiTreeRect((*listed)["elements"], "Panel") == movedRect);
			REQUIRE(setup.Call("play.stop", Json::object()).has_value());
		}

		// Decision 8 and Architecture §13.5 (the W22.1 review): the clip, visibility and short component forms in both
		// formats, and the text outline line by line: the header, the canvas line, the box-drawn prefixes of every depth and
		// the clipped and hidden markers. At 200 x 100 scene pixels and scale 1: a panel that clips its children holds a
		// nested pair inside its clip and an element outside it; a stack container places its cell; an element lies off the
		// scene image.
		TEST_CASE("UiMethods: ui.tree reports clips, hidden elements, sheets and containers in its JSON and its text outline")
		{
			Test::AutomationFixture setup("UiTreeOutline");
			const Result<Json> sheet = setup.Call("asset.create",
				ParseUiMethodJson(R"({"type": "SpriteSheet", "path": "Assets/Ui/Panels.spritesheet", "values": {"Frames": [
					{"Rect": {"X": 0, "Y": 0, "Width": 4, "Height": 4}}, {"Rect": {"X": 4, "Y": 0, "Width": 4, "Height": 4}}]}})"));
			REQUIRE_MESSAGE(sheet.has_value(), sheet.error().ToString());
			const std::string sheetId = JsonReader((*sheet)["asset"]["id"]).ReadString().value_or(std::string());
			REQUIRE(sheetId.size() == 16);
			Json batch = ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Panel","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,10],"Size":[100,50],"ClipChildren":true},
					"UiImage":{"Frame":1}}}},
				{"method":"entity.create","params":{"name":"Inner","parent":{"$ref":"1.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[5,5],"Size":[20,10]}}}},
				{"method":"entity.create","params":{"name":"Deep","parent":{"$ref":"2.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[1,1],"Size":[0,0]}}}},
				{"method":"entity.create","params":{"name":"Outside","parent":{"$ref":"1.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[120,5],"Size":[20,10]}}}},
				{"method":"entity.create","params":{"name":"Row","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[0,70],"Size":[60,20]},
					"UiLayout":{"Kind":"Stack","Direction":"Horizontal"}}}},
				{"method":"entity.create","params":{"name":"Cell","parent":{"$ref":"5.entity.id"},"components":{"UiRect":{"Size":[20,20]}}}},
				{"method":"entity.create","params":{"name":"Offscreen","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[300,0],"Size":[10,10]}}}}]})");
			batch["ops"][1]["params"]["components"]["UiImage"]["Sheet"] = sheetId;
			REQUIRE(setup.Call("edit.batch", batch).has_value());

			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			const Json& elements = (*listed)["elements"];
			REQUIRE(elements.size() == 8);
			std::vector<std::string> names;
			std::vector<std::string> ids;
			for (const Json& element : elements)
			{
				names.push_back(JsonReader(element["name"]).ReadString().value_or(std::string()));
				ids.push_back(JsonReader(element["id"]).ReadString().value_or(std::string()).substr(0, 8));
			}
			CHECK(names == std::vector<std::string>{ "Hud", "Panel", "Inner", "Deep", "Outside", "Row", "Cell", "Offscreen" });
			const Json panelClip{ { "x", 10 }, { "y", 10 }, { "width", 100 }, { "height", 50 } };
			// The panel clips its descendants, not itself.
			CHECK(elements[1]["clipped"] == Json(false));
			CHECK(elements[1]["visible"] == Json(true));
			for (const size_t inside : { 2u, 3u })
			{
				CAPTURE(inside);
				CHECK(elements[inside]["clipped"] == Json(true));
				CHECK(elements[inside]["clip"] == panelClip);
				CHECK(elements[inside]["visible"] == Json(true));
			}
			CHECK(elements[3]["depth"] == Json(3));
			// Outside the panel's clip: clipped and covering no pixel.
			CHECK(elements[4]["rect"] == Json{ { "x", 130 }, { "y", 15 }, { "width", 20 }, { "height", 10 } });
			CHECK(elements[4]["clipped"] == Json(true));
			CHECK(elements[4]["clip"] == panelClip);
			CHECK(elements[4]["visible"] == Json(false));
			// The stack places its cell at the container's start; the element off the scene image covers no pixel.
			CHECK(elements[6]["rect"] == Json{ { "x", 0 }, { "y", 70 }, { "width", 20 }, { "height", 20 } });
			CHECK(elements[7]["clipped"] == Json(false));
			CHECK(elements[7]["visible"] == Json(false));

			Result<Json> text = setup.Call("ui.tree", Json{ { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			const std::vector<std::string> lines = SplitUiOutline(JsonReader((*text)["text"]).ReadString().value_or(std::string()));
			REQUIRE(lines.size() == 9);
			CHECK(lines[0].starts_with("Main.scene  rev "));
			CHECK(lines[0].ends_with("  200x100 scene pixels  7 elements"));
			CHECK(lines[1] == "Hud  " + ids[0] + "  UiCanvas(sort 0, scale 1)");
			CHECK(lines[2] == "├─ Panel  " + ids[1] + "  UiImage(Ui/Panels.spritesheet#1)  (10,10 100x50)");
			CHECK(lines[3] == "│  ├─ Inner  " + ids[2] + "  (15,15 20x10)  clipped");
			CHECK(lines[4] == "│  │  └─ Deep  " + ids[3] + "  (15,15 20x10)  clipped");
			CHECK(lines[5] == "│  └─ Outside  " + ids[4] + "  (130,15 20x10)  clipped  hidden");
			CHECK(lines[6] == "├─ Row  " + ids[5] + "  UiLayout(Stack Horizontal)  (0,70 60x20)");
			CHECK(lines[7] == "│  └─ Cell  " + ids[6] + "  (0,70 20x20)");
			CHECK(lines[8] == "└─ Offscreen  " + ids[7] + "  (300,0 10x10)  hidden");
		}

		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 12): a HorizontalReverse row places its first child at its
		// right edge, and the text outline names its direction.
		TEST_CASE("UiMethods: ui.tree lays a HorizontalReverse row out from the right and names its direction in the outline")
		{
			Test::AutomationFixture setup("UiTreeReverseRow");
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Row","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,20],"Size":[100,20]},
					"UiLayout":{"Kind":"Stack","Direction":"HorizontalReverse","Spacing":[5,0]}}}},
				{"method":"entity.create","params":{"name":"First","parent":{"$ref":"1.entity.id"},"components":{"UiRect":{"Size":[30,20]}}}},
				{"method":"entity.create","params":{"name":"Second","parent":{"$ref":"1.entity.id"},"components":{"UiRect":{"Size":[20,20]}}}}]})"))
					.has_value());
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			CHECK(FindUiTreeRect((*listed)["elements"], "First") == Json{ { "x", 80 }, { "y", 20 }, { "width", 30 }, { "height", 20 } });
			CHECK(FindUiTreeRect((*listed)["elements"], "Second") == Json{ { "x", 55 }, { "y", 20 }, { "width", 20 }, { "height", 20 } });
			Result<Json> text = setup.Call("ui.tree", Json{ { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			const std::vector<std::string> lines = SplitUiOutline(JsonReader((*text)["text"]).ReadString().value_or(std::string()));
			REQUIRE(lines.size() == 5);
			CHECK(lines[2].contains("UiLayout(Stack HorizontalReverse)  (10,20 100x20)"));
		}

		TEST_CASE("UiMethods: ui.tree refuses a canvas reference without a UiCanvas, and one of width and height alone")
		{
			Test::AutomationFixture setup("UiTreeErrors");
			CreateUi(setup);
			const Result<Json> notCanvas = setup.Call("ui.tree", Json{ { "canvas", "/Hud/Panel" } });
			REQUIRE_FALSE(notCanvas.has_value());
			CHECK(notCanvas.error().GetCode() == ErrorCode::InvalidArgument);
			const Result<Json> oneSize = setup.Call("ui.tree", Json{ { "width", 320 } });
			REQUIRE_FALSE(oneSize.has_value());
			CHECK(oneSize.error().GetCode() == ErrorCode::InvalidArgument);
			const Result<Json> canvas = setup.Call("ui.tree", Json{ { "canvas", "/Hud" }, { "format", "Json" }, { "depth", 1 } });
			REQUIRE_MESSAGE(canvas.has_value(), canvas.error().ToString());
			CHECK((*canvas)["elements"].size() == 2);
		}

		// C22.2 (Docs/Decisions/0033-m22-contract.md decision 31; stream A): the interaction fields W22.1 reserved, the widget
		// kind and Interactable from the components in both scenes, Focused, Hovered and Pressed from the play session's state,
		// and the widgets' short forms and markers in the text outline.
		TEST_CASE("UiMethods: ui.tree reports each element's widget and the play session's focus, hover and press")
		{
			Test::AutomationFixture setup("UiTreeWidgets");
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Widgets","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Play","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,10],"Size":[100,40]},"UiImage":{},"UiButton":{}}}},
				{"method":"entity.create","params":{"name":"Sound","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,60],"Size":[30,30]},"UiImage":{},
					"UiToggle":{"IsOn":true,"Interactable":false}}}},
				{"method":"entity.create","params":{"name":"Music","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[50,60],"Size":[30,30]},"UiToggle":{}}}},
				{"method":"entity.create","params":{"name":"Volume","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,100],"Size":[100,20]},
					"UiSlider":{"Value":12.4,"Max":10,"WholeNumbers":true}}}},
				{"method":"entity.create","params":{"name":"List","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[150,10],"Size":[50,50]},"UiScrollView":{}}}},
				{"method":"entity.create","params":{"name":"Items","parent":{"$ref":"5.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[50,150]}}}},
				{"method":"entity.update","params":{"entity":"/Hud/List","components":{
					"UiScrollView":{"Content":"/Hud/List/Items","ScrollPosition":[0,300]}}}}]})"))
					.has_value());
			const auto findEntry = [](const Json& elements, std::string_view name)
			{
				for (const Json& element : elements)
				{
					if (element["name"] == Json(name))
						return element;
				}
				return Json();
			};

			Result<Json> edit = setup.Call("ui.tree", Json{ { "format", "Json" } });
			REQUIRE_MESSAGE(edit.has_value(), edit.error().ToString());
			Json play = findEntry((*edit)["elements"], "Play");
			CHECK(play["widget"] == Json("Button"));
			CHECK(play["interactable"] == Json(true));
			CHECK(play["focused"] == Json(false));
			const Json sound = findEntry((*edit)["elements"], "Sound");
			CHECK(sound["widget"] == Json("Toggle"));
			CHECK(sound["interactable"] == Json(false));
			CHECK(findEntry((*edit)["elements"], "Hud")["widget"] == Json(""));
			const Result<Json> outline = setup.Call("ui.tree", Json::object());
			REQUIRE_MESSAGE(outline.has_value(), outline.error().ToString());
			const std::string text = JsonReader((*outline)["text"]).ReadString().value_or(std::string());
			CHECK(text.find("UiButton") != std::string::npos);
			CHECK(text.find("UiToggle(on)") != std::string::npos);
			CHECK(text.find("UiToggle(off)") != std::string::npos);
			CHECK(text.find("disabled") != std::string::npos);
			// The values as read: the whole-number slider's 12.4 clamped to its Max, 10, and the scroll position 300 clamped
			// to the content's overflow, 150 - 50 = 100, on the vertical axis only.
			CHECK(text.find("UiSlider(10)") != std::string::npos);
			CHECK(text.find("UiScrollView(0,100)") != std::string::npos);
			CHECK(findEntry((*edit)["elements"], "Volume")["widget"] == Json("Slider"));
			CHECK(findEntry((*edit)["elements"], "List")["widget"] == Json("ScrollView"));

			// A press on Play in the play session hovers, presses and focuses it.
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }).has_value());
			const Json press = Json::array({ Json{ { "type", "mouseButton" }, { "button", "Left" }, { "state", "down" }, { "position", Json::array({ 20, 20 }) } } });
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 }, { "render", "none" }, { "input", press } }).has_value());
			const Result<Json> played = setup.Call("ui.tree", Json{ { "format", "Json" }, { "target", "play" } });
			REQUIRE_MESSAGE(played.has_value(), played.error().ToString());
			play = findEntry((*played)["elements"], "Play");
			CHECK(play["focused"] == Json(true));
			CHECK(play["hovered"] == Json(true));
			CHECK(play["pressed"] == Json(true));
			const Result<Json> playedOutline = setup.Call("ui.tree", Json{ { "target", "play" } });
			REQUIRE_MESSAGE(playedOutline.has_value(), playedOutline.error().ToString());
			CHECK(JsonReader((*playedOutline)["text"]).ReadString().value_or(std::string()).find("focused hovered pressed") != std::string::npos);
			REQUIRE(setup.Call("play.stop", Json::object()).has_value());
		}

		// C22.3 (Docs/Decisions/0033-m22-contract.md decision 53; stream T): a text input in ui.tree.
		TEST_CASE("UiMethods: ui.tree reports a text input as TextInput with its text")
		{
			Test::AutomationFixture setup("UiTreeTextInput");
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Form","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Name","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[120,24]},"UiImage":{},"UiTextInput":{"Text":"Ada"}}}}]})"))
					.has_value());
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			const Json& field = (*listed)["elements"][1];
			CHECK(field["widget"] == Json("TextInput"));
			CHECK(field["interactable"] == Json(true));
			CHECK(field["text"] == Json("Ada"));
			CHECK(field["components"] == Json::array({ "UiRect", "UiImage", "UiTextInput" }));
			Result<Json> text = setup.Call("ui.tree", Json::object());
			REQUIRE(text.has_value());
			CHECK(JsonReader((*text)["text"]).ReadString().value_or(std::string()).contains("UiTextInput(\"Ada\")"));
		}

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3N): an element's raw image in the JSON
		// (null without one) and in the outline, by its camera's name or its texture's path.
		TEST_CASE("UiMethods: ui.tree reports a raw image's texture, camera and UV rectangle, and null without one")
		{
			Test::AutomationFixture setup("UiTreeRawImage");
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"MapCamera","components":{"Camera":{},"CameraTarget":{}}}},
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Minimap","parent":{"$ref":"1.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[64,64]},
					"UiRawImage":{"Camera":{"$ref":"0.entity.id"},"UvRect":[0.25,0.5,0.5,0.25]}}}},
				{"method":"entity.create","params":{"name":"Plain","parent":{"$ref":"1.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[8,8]},"UiImage":{}}}}]})"))
					.has_value());
			const std::string camera = setup.GetEditor().GetScene().FindEntityByPath("/MapCamera").GetUUID().ToString();
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			const Json& elements = (*listed)["elements"];
			REQUIRE(elements.size() == 3);
			CHECK(elements[0]["rawImage"].is_null());
			CHECK(elements[1]["rawImage"] == Json{ { "texture", "" }, { "camera", camera }, { "uvRect", Json::array({ 0.25, 0.5, 0.5, 0.25 }) }, { "presentationImage", "" } });
			CHECK(elements[1]["components"] == Json::array({ "UiRect", "UiRawImage" }));
			CHECK(elements[2]["rawImage"].is_null());
			Result<Json> text = setup.Call("ui.tree", Json::object());
			REQUIRE(text.has_value());
			CHECK(JsonReader((*text)["text"]).ReadString().value_or(std::string()).contains("UiRawImage(MapCamera, uv 0.25,0.5 0.5x0.25)"));

			// The W52.1 review's finding 6: a texture source (its reference path, the outline's without "Assets/"), neither source
			// ("none"), and a camera the scene does not hold (the outline's first 8 digits of its id).
			EditorContext& editor = setup.GetEditor();
			auto pixels = CreateImage(4, 4, nvrhi::Format::RGBA8_UNORM);
			REQUIRE(pixels);
			REQUIRE(FileSystem::CreateDirectories(editor.GetProject().GetRoot() / "Assets/Textures"));
			REQUIRE(WritePng(editor.GetProject().GetRoot() / "Assets/Textures/Chart.png", *pixels));
			REQUIRE(editor.GetAssets().Refresh());
			editor.GetAssets().WaitIdle();
			const auto chart = editor.GetAssets().Resolve("Assets/Textures/Chart.png");
			REQUIRE(chart);
			const std::string lost = UUID(0x1234abcd5678ef90ull).ToString();
			const std::string hud = editor.GetScene().FindEntityByPath("/Hud").GetUUID().ToString();
			const auto create = [&setup, &hud](std::string_view name, Json rawImage)
			{
				REQUIRE(setup.Call("entity.create", Json{ { "name", name }, { "parent", hud }, { "components", Json{ { "UiRect", Json{ { "AnchorMin", Json::array({ 0, 0 }) }, { "AnchorMax", Json::array({ 0, 0 }) }, { "Size", Json::array({ 8, 8 }) } } }, { "UiRawImage", std::move(rawImage) } } } })
						.has_value());
			};
			create("Chart", Json{ { "Texture", chart->ToString() } });
			create("Blank", Json::object());
			create("Lost", Json{ { "Camera", lost } });
			listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			std::map<std::string, Json> byName;
			for (const Json& element : (*listed)["elements"])
				byName[JsonReader(element["name"]).ReadString().value_or(std::string())] = element;
			const Json whole = Json::array({ 0.0, 0.0, 1.0, 1.0 });
			CHECK(byName["Chart"]["rawImage"] == Json{ { "texture", "Assets/Textures/Chart.png" }, { "camera", "" }, { "uvRect", whole }, { "presentationImage", "" } });
			CHECK(byName["Blank"]["rawImage"] == Json{ { "texture", "" }, { "camera", "" }, { "uvRect", whole }, { "presentationImage", "" } });
			CHECK(byName["Lost"]["rawImage"] == Json{ { "texture", "" }, { "camera", lost }, { "uvRect", whole }, { "presentationImage", "" } });
			text = setup.Call("ui.tree", Json::object());
			REQUIRE(text.has_value());
			const std::string outline = JsonReader((*text)["text"]).ReadString().value_or(std::string());
			CHECK(outline.contains("UiRawImage(Textures/Chart.png, uv 0,0 1x1)"));
			CHECK(outline.contains("UiRawImage(none, uv 0,0 1x1)"));
			CHECK(outline.contains(std::format("UiRawImage({}, uv 0,0 1x1)", lost.substr(0, 8))));
		}

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3I): the play session's presentation image of a raw image, never
		// the edit scene's.
		TEST_CASE("UiMethods: ui.tree reports a raw image's presentation image")
		{
			Test::AutomationFixture setup("UiTreePhoto");
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Journal","ops":[
				{"method":"entity.create","params":{"name":"Journal","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Page","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[64,48]},"UiRawImage":{}}}}]})"))
					.has_value());
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }).has_value());
			const Result<Json> shown = setup.Call("script.eval",
				Json{ { "context", "play" }, { "code", R"(Scene.FindByName("Page").UiRawImage:SetPresentationImage("Goat_1"))" } });
			REQUIRE_MESSAGE(shown.has_value(), shown.error().ToString());
			const auto rawImage = [&setup](std::string_view target)
			{
				const Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "target", target } });
				REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
				for (const Json& element : (*listed)["elements"])
				{
					if (element["name"] == Json("Page"))
						return element["rawImage"];
				}
				FAIL("ui.tree lists no Page");
				return Json();
			};
			const Json whole = Json::array({ 0.0, 0.0, 1.0, 1.0 });
			CHECK(rawImage("play") == Json{ { "texture", "" }, { "camera", "" }, { "uvRect", whole }, { "presentationImage", "Goat_1" } });
			CHECK(rawImage("edit")["presentationImage"] == Json(""));
			REQUIRE(setup.Call("script.eval", Json{ { "context", "play" }, { "code", R"(Scene.FindByName("Page").UiRawImage:SetPresentationImage(nil))" } }).has_value());
			CHECK(rawImage("play")["presentationImage"] == Json(""));
			REQUIRE(setup.Call("play.stop", Json::object()).has_value());
		}

		// C22.3 (decision 53; stream W): a World canvas in ui.tree, in its own pixels, whatever the scene resolution.
		TEST_CASE("UiMethods: ui.tree reports a World canvas and its elements in the canvas's own pixels")
		{
			Test::AutomationFixture setup("UiTreeWorld");
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Board","components":{"UiCanvas":{"RenderMode":"World","WorldWidth":300,"WorldHeight":150}}}},
				{"method":"entity.create","params":{"name":"Sign","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,20],"Size":[30,40]},"UiImage":{}}}}]})"))
					.has_value());
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			const Json& elements = (*listed)["elements"];
			REQUIRE(elements.size() == 2);
			CHECK(elements[0]["worldCanvas"] == Json(true));
			CHECK(elements[0]["rect"] == Json{ { "x", 0 }, { "y", 0 }, { "width", 300 }, { "height", 150 } });
			CHECK(elements[1]["worldCanvas"] == Json(true));
			CHECK(elements[1]["rect"] == Json{ { "x", 10 }, { "y", 20 }, { "width", 30 }, { "height", 40 } });
			CHECK(elements[1]["visible"] == Json(true));
		}

		// M25's friction F02 (Docs/Decisions/0036-m25-tetris-pixel-art.md): each text's box where the Ui pass lays it out in
		// its rectangle, in scene pixels, and whether it reaches beyond the rectangle; the outline marks a text that does.
		TEST_CASE("UiMethods: ui.tree reports each text's laid-out box and whether it overflows its rectangle")
		{
			// The Default font measures the texts: the fixture mounts the engine's resources.
			Test::AutomationFixture setup("UiTreeTextBounds", true, std::nullopt, true);
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{"ScaleFactor":2}}}},
				{"method":"entity.create","params":{"name":"Fits","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[5,5],"Size":[50,10]},
					"UiText":{"Text":"Score","Size":5,"Alignment":"Right","VerticalAlignment":"Middle","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Wide","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[5,20],"Size":[10,10]},
					"UiText":{"Text":"A label far wider than its box","Size":5,"Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Tall","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[5,35],"Size":[50,4]},
					"UiText":{"Text":"Score","Size":8,"VerticalAlignment":"Bottom"}}}},
				{"method":"entity.create","params":{"name":"Panel","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[60,5],"Size":[20,20]},"UiImage":{}}}},
				{"method":"entity.create","params":{"name":"Hidden","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[300,0],"Size":[20,10]},"UiText":{"Text":"Off"}}}}]})"))
					.has_value());
			// The Default font's line box: (Ascent - Descent) em at the text's size in scene pixels (the canvas scales by 2).
			const Result<AssetRef<Asset>> loaded = setup.GetEditor().GetAssets().Load(BuiltinAssetHandles::DefaultFont);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<FontData> font = AssetCast<FontData>(*loaded);
			REQUIRE(font != nullptr);
			const auto lineHeight = [&font](float size)
			{
				return (font->Ascent - font->Descent) * size;
			};

			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			std::map<std::string, Json> elements;
			for (const Json& element : (*listed)["elements"])
				elements[JsonReader(element["name"]).ReadString().value_or(std::string())] = element;
			const auto box = [&elements](const std::string& name, std::string_view member)
			{
				return JsonReader(elements[name]["textBounds"][std::string(member)]).ReadFloat().value_or(-1.0f);
			};

			// Right-aligned and centred in (10,10 100x20) at 10 pixels per em: its right edge on the rectangle's, its line box
			// centred, inside.
			CHECK(elements["Fits"]["textOverflows"] == Json(false));
			CHECK(box("Fits", "x") + box("Fits", "width") == doctest::Approx(110.0f).epsilon(1e-5));
			CHECK(box("Fits", "x") > 10.0f);
			CHECK(box("Fits", "height") == doctest::Approx(lineHeight(10.0f)));
			CHECK(box("Fits", "y") == doctest::Approx(10.0f + (20.0f - lineHeight(10.0f)) / 2.0f));
			// Left-aligned without wrapping in (10,40 20x20): wider than its rectangle.
			CHECK(elements["Wide"]["textOverflows"] == Json(true));
			CHECK(box("Wide", "x") == 10.0f);
			CHECK(box("Wide", "y") == 40.0f);
			CHECK(box("Wide", "width") > 20.0f);
			// Bottom-aligned in (10,70 100x8) at 16 pixels per em: the line box rises above the rectangle's top.
			CHECK(elements["Tall"]["textOverflows"] == Json(true));
			CHECK(box("Tall", "y") + box("Tall", "height") == doctest::Approx(78.0f));
			CHECK(box("Tall", "y") < 70.0f);
			// An element without text, a canvas and a hidden text report no box.
			const Json none{ { "x", 0 }, { "y", 0 }, { "width", 0 }, { "height", 0 } };
			const std::vector<std::string> withoutText = { "Hud", "Panel", "Hidden" };
			for (const std::string& name : withoutText)
			{
				CAPTURE(name);
				CHECK(elements[name]["textBounds"] == none);
				CHECK(elements[name]["textOverflows"] == Json(false));
			}

			// The outline marks the two that overflow, after their rectangles.
			Result<Json> text = setup.Call("ui.tree", Json{ { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			for (const std::string& line : SplitUiOutline(JsonReader((*text)["text"]).ReadString().value_or(std::string())))
			{
				CAPTURE(line);
				const bool overflowing = line.contains("Wide  ") || line.contains("Tall  ");
				CHECK(line.ends_with("  overflows") == overflowing);
			}
		}

		// The milestone review of M25's F02 (Docs/Decisions/0036-m25-tetris-pixel-art.md): ui.tree measures each text where the Ui
		// pass lays it out with a copy of its placement and font chain (UiPass.cpp's PlanGlyphs and BuildUiFontChain, the font
		// and text pipeline, which phase 3's ledger gives M25 only for its named text fixes), so this ties the copy to what the Ui
		// pass draws: left-, centre- and right-aligned texts at the top, middle and bottom of their rectangles, a wrapped text, a
		// text partly drawn by its font's fallback, and a focused text input whose caret moves its long text inside its field;
		// and M38's Start and End (Docs/Decisions/0055-m38-runtime-locale.md decision 11) on a Latin and an Arabic text, which
		// sit at their paragraph's start and end: the Arabic one's start is its rectangle's right edge.
		TEST_CASE("UiMethods: ui.tree's text boxes are where the Ui pass lays the texts out")
		{
			// The Default font measures the texts: the fixture mounts the engine's resources.
			Test::AutomationFixture setup("UiTreeTextPlacement", true, std::nullopt, true);
			// A font with four glyphs (A, O, V and the space) that falls back to the Default font for the rest.
			const std::string glyphs = (Test::GetTestDataPath("Assets/Fonts") / "Glyphs.ttf").generic_string();
			Result<Json> imported = setup.Call("asset.import", Json{ { "source", glyphs }, { "destDir", "Assets/Fonts" } });
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			Result<Json> fallback = setup.Call("asset.setImportSettings",
				Json{ { "asset", "Assets/Fonts/Glyphs.ttf" }, { "settings", Json{ { "Fallbacks", Json::array({ BuiltinAssetHandles::DefaultFont.ToString() }) } } } });
			REQUIRE_MESSAGE(fallback.has_value(), fallback.error().ToString());
			Result<Json> reimported = setup.Call("asset.reimport", Json{ { "asset", "Assets/Fonts/Glyphs.ttf" } });
			REQUIRE_MESSAGE(reimported.has_value(), reimported.error().ToString());
			const std::string arabic = (Test::GetTestDataPath("Assets/Fonts") / "NotoSansArabic-Regular.ttf").generic_string();
			Result<Json> arabicImported = setup.Call("asset.import", Json{ { "source", arabic }, { "destDir", "Assets/Fonts" }, { "settings", Json{ { "Ranges", Json::array({ Json{ { "First", 0x0600 }, { "Last", 0x06FF } } }) } } } });
			REQUIRE_MESSAGE(arabicImported.has_value(), arabicImported.error().ToString());
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Texts","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Left","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,10],"Size":[120,30]},
					"UiText":{"Text":"Score 1200","Size":12,"Alignment":"Left","VerticalAlignment":"Top","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Centre","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,50],"Size":[120,30]},
					"UiText":{"Text":"Score 1200","Size":12,"Alignment":"Center","VerticalAlignment":"Middle","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Right","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,90],"Size":[120,30]},
					"UiText":{"Text":"Score 1200","Size":12,"Alignment":"Right","VerticalAlignment":"Bottom","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Wrapped","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[150,10],"Size":[60,80]},
					"UiText":{"Text":"A label that wraps over several lines","Size":10,"Alignment":"Center","VerticalAlignment":"Middle","Wrap":true}}}},
				{"method":"entity.create","params":{"name":"Fallback","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[150,100],"Size":[80,20]},
					"UiText":{"Text":"AVOID","Font":"Assets/Fonts/Glyphs.ttf","Size":12,"Alignment":"Center","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Name","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,130],"Size":[60,16]},"UiImage":{},
					"UiTextInput":{"Text":"a name far longer than its field","Caret":32}}}},
				{"method":"entity.create","params":{"name":"Value","parent":{"$ref":"6.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[1,1],"Size":[0,0]},"UiText":{"Size":10,"Wrap":false}}}},
				{"method":"entity.update","params":{"entity":"/Hud/Name","components":{"UiTextInput":{"TextElement":"/Hud/Name/Value"}}}},
				{"method":"entity.create","params":{"name":"LatinStart","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[80,122],"Size":[60,12]},
					"UiText":{"Text":"Start","Size":10,"Alignment":"Start","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"LatinEnd","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[80,140],"Size":[60,12]},
					"UiText":{"Text":"End","Size":10,"Alignment":"End","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"ArabicStart","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[150,122],"Size":[80,12]},
					"UiText":{"Text":"\u0634\u062c\u0631\u0629","Font":"Assets/Fonts/NotoSansArabic-Regular.ttf","Size":10,"Alignment":"Start","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"ArabicEnd","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[150,140],"Size":[80,12]},
					"UiText":{"Text":"\u0634\u062c\u0631\u0629","Font":"Assets/Fonts/NotoSansArabic-Regular.ttf","Size":10,"Alignment":"End","Wrap":false}}}}]})"))
					.has_value());
			AssetManager& assets = setup.GetEditor().GetAssets();

			// The edit scene at an explicit resolution: ComputeUiLayout's table, drawn without a session's interaction.
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 240 }, { "height", 160 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			const Scene& scene = setup.GetEditor().GetScene();
			UiDrawList list;
			AppendUiDrawItems(scene, ComputeUiLayout(scene, glm::uvec2(240, 160)), list);
			std::map<std::string, UiPassTextBox> boxes = CheckUiTreeTextBoxes((*listed)["elements"], list, assets);
			CHECK(boxes.size() == 10);
			// Start and End: the Latin texts at their rectangles' left and right edges, the Arabic ones the other way round.
			CHECK(boxes["LatinStart"].Min.x == doctest::Approx(80.0f));
			CHECK(boxes["LatinEnd"].Max.x == doctest::Approx(140.0f));
			CHECK(boxes["ArabicStart"].Max.x == doctest::Approx(230.0f));
			CHECK(boxes["ArabicEnd"].Min.x == doctest::Approx(150.0f));
			CHECK(boxes["ArabicStart"].Min.x > 150.0f);
			// The wrapped text takes several lines, the fallback draws part of "AVOID", and no caret is drawn outside play.
			CHECK(boxes["Wrapped"].Max.y - boxes["Wrapped"].Min.y > 20.0f);
			CHECK(boxes["Fallback"].FallbackGlyph);
			CHECK_FALSE(boxes["Value"].Caret);

			// The play scene, its text input focused by a press: the session's layout and interaction, whose caret at the end of
			// the long text moves the text left inside the field.
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }).has_value());
			const Json press = Json::array({ Json{ { "type", "mouseButton" }, { "button", "Left" }, { "state", "down" }, { "position", Json::array({ 40, 138 }) } } });
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 }, { "render", "none" }, { "input", press } }).has_value());
			Result<Json> played = setup.Call("ui.tree", Json{ { "format", "Json" }, { "target", "play" } });
			REQUIRE_MESSAGE(played.has_value(), played.error().ToString());
			const PlaySession* session = setup.GetEditor().GetPlay().GetSession();
			REQUIRE(session != nullptr);
			UiDrawList playedList;
			AppendUiDrawItems(session->GetScene(), session->GetUi().GetLayout(), playedList, &session->GetUi().GetInteraction());
			std::map<std::string, UiPassTextBox> playedBoxes = CheckUiTreeTextBoxes((*played)["elements"], playedList, assets);
			REQUIRE(playedBoxes.contains("Value"));
			CHECK(playedBoxes["Value"].Caret);
			CHECK(playedBoxes["Value"].Min.x < 10.0f);
			REQUIRE(setup.Call("play.stop", Json::object()).has_value());
		}

		// M53 (Docs/Decisions/0072-m53-fonts-from-text.md decision 3H): each text's lines, by the byte ranges of the measurement
		// the Ui pass lays it out with: a text wrapped at its spaces, a text split at its line feeds (a carriage return stays on
		// its line, an empty line is an empty string), a line cut as text is, and no lines for an element that draws no text.
		TEST_CASE("UiMethods: ui.tree reports each text's lines by their byte ranges")
		{
			// The Default font measures the texts: the fixture mounts the engine's resources.
			Test::AutomationFixture setup("UiTreeTextLines", true, std::nullopt, true);
			Json batch = ParseUiMethodJson(R"({"label":"Texts","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Wrapped","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,10],"Size":[60,80]},
					"UiText":{"Text":"A label that wraps over several lines","Size":10,"Wrap":true}}}},
				{"method":"entity.create","params":{"name":"Feeds","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[80,10],"Size":[60,80]},
					"UiText":{"Text":"One\nTwo\r\n\nThree","Size":10,"Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Long","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,100],"Size":[60,20]},
					"UiText":{"Size":4,"Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Empty","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[150,10],"Size":[40,20]},"UiText":{"Text":""}}}},
				{"method":"entity.create","params":{"name":"Panel","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[150,40],"Size":[40,20]},"UiImage":{}}}}]})");
			batch["ops"][3]["params"]["components"]["UiText"]["Text"] = std::string(300, 'x');
			REQUIRE(setup.Call("edit.batch", batch).has_value());
			AssetManager& assets = setup.GetEditor().GetAssets();

			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 240 }, { "height", 160 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			std::map<std::string, std::vector<std::string>> lines;
			std::string wrappedId;
			for (const Json& element : (*listed)["elements"])
			{
				std::vector<std::string> texts;
				for (const Json& line : element["lines"])
					texts.push_back(JsonReader(line).ReadString().value_or(std::string()));
				const std::string name = JsonReader(element["name"]).ReadString().value_or(std::string());
				if (name == "Wrapped")
					wrappedId = JsonReader(element["id"]).ReadString().value_or(std::string());
				lines[name] = std::move(texts);
			}

			// The wrapped text's lines are its measurement's byte ranges (as the Ui pass measures its draw item), each break space
			// on neither line, so they join with spaces to its text.
			const Scene& scene = setup.GetEditor().GetScene();
			UiDrawList list;
			AppendUiDrawItems(scene, ComputeUiLayout(scene, glm::uvec2(240, 160)), list);
			const auto wrapped = std::ranges::find_if(list.Items, [&wrappedId](const UiDrawItem& item)
			{
				return item.Kind == UiDrawKind::Text && item.Entity.ToString() == wrappedId;
			});
			REQUIRE(wrapped != list.Items.end());
			std::vector<AssetRef<FontData>> chain;
			std::vector<const FontData*> fonts;
			for (const AssetHandle handle : BuildUiFontChain(wrapped->Font, assets))
			{
				chain.push_back(assets.GetOrPlaceholder<FontData>(handle));
				REQUIRE(chain.back() != nullptr);
				fonts.push_back(chain.back().get());
			}
			const TextMeasurement measured = MeasureText(fonts, wrapped->Text,
				{ .Size = wrapped->FontSize, .LineSpacing = wrapped->LineSpacing, .Wrap = TextWrap::Word, .MaxWidth = wrapped->Max.x - wrapped->Min.x });
			REQUIRE(measured.Lines.size() > 1);
			std::vector<std::string> expected;
			std::string joined;
			for (const TextMeasuredLine& line : measured.Lines)
			{
				expected.push_back(wrapped->Text.substr(line.ByteBegin, line.ByteEnd - line.ByteBegin));
				joined += (joined.empty() ? "" : " ") + expected.back();
			}
			CHECK(lines["Wrapped"] == expected);
			CHECK(joined == "A label that wraps over several lines");
			// Line feeds split the lines and belong to none; a carriage return stays on its line.
			CHECK(lines["Feeds"] == std::vector<std::string>{ "One", "Two\r", "", "Three" });
			// A line is cut to 256 bytes with an ellipsis, as text is.
			CHECK(lines["Long"] == std::vector<std::string>{ std::string(256, 'x') + "\xE2\x80\xA6" });
			// No text drawn, no lines.
			for (const std::string_view name : { "Hud", "Empty", "Panel" })
			{
				CAPTURE(name);
				CHECK(lines[std::string(name)].empty());
			}
		}

		// M25's friction F11 (Docs/Decisions/0036-m25-tetris-pixel-art.md): every entry reports the scale of its canvas, the
		// scene pixels per canvas unit that turn its pixel measurements into the canvas units UiRect takes, an element its own
		// canvas's: a constant-pixel-size canvas's, a match-height canvas's at the resolution laid out at, and a canvas nested
		// below another canvas's element its own.
		TEST_CASE("UiMethods: ui.tree reports every entry's canvas scale, an element's its canvas's")
		{
			Test::AutomationFixture setup("UiTreeScale");
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{"ScaleFactor":2}}}},
				{"method":"entity.create","params":{"name":"Panel","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[40,20]}}}},
				{"method":"entity.create","params":{"name":"Label","parent":{"$ref":"1.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[1,1],"Size":[0,0]}}}},
				{"method":"entity.create","params":{"name":"Inset","parent":{"$ref":"1.entity.id"},"components":{"UiCanvas":{"ScaleFactor":3,"SortOrder":1}}}},
				{"method":"entity.create","params":{"name":"Badge","parent":{"$ref":"3.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[5,5]}}}},
				{"method":"entity.create","params":{"name":"Menu","components":{"UiCanvas":{"ScaleMode":"MatchHeight","ReferenceHeight":25,"SortOrder":2}}}},
				{"method":"entity.create","params":{"name":"Item","parent":{"$ref":"5.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[10,5]}}}}]})"))
					.has_value());
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			std::vector<std::pair<std::string, Json>> scales;
			for (const Json& element : (*listed)["elements"])
				scales.emplace_back(JsonReader(element["name"]).ReadString().value_or(std::string()), element["scale"]);
			// Draw order: Hud (sort 0), Inset (sort 1), Menu (sort 2), each followed by its elements. Menu matches 25 units to the
			// 100 scene pixels laid out at.
			const std::vector<std::pair<std::string, Json>> expected = { { "Hud", Json(2) }, { "Panel", Json(2) }, { "Label", Json(2) },
				{ "Inset", Json(3) }, { "Badge", Json(3) }, { "Menu", Json(4) }, { "Item", Json(4) } };
			CHECK(scales == expected);
			CHECK(FindUiTreeRect((*listed)["elements"], "Item") == Json{ { "x", 0 }, { "y", 0 }, { "width", 40 }, { "height", 20 } });
		}

		// M25's friction F10 (Docs/Decisions/0036-m25-tetris-pixel-art.md): ui.tree {includeInactive: true} lists the inactive
		// canvases and elements too, each laid out, and its text measured, as if it were active, and marked inactive in both
		// formats (JSON active false, the outline's "inactive"); without it nothing changes. The target scene is only read: a
		// copy is laid out, in the edit scene (its revision and flags unchanged) and the play scene (the session's tick and
		// state hash unchanged) alike.
		TEST_CASE("UiMethods: ui.tree lists inactive canvases and elements on request, laid out as if active and marked inactive")
		{
			// The Default font measures the texts: the fixture mounts the engine's resources.
			Test::AutomationFixture setup("UiTreeInactive", true, std::nullopt, true);
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{"ScaleFactor":2}}}},
				{"method":"entity.create","params":{"name":"Score","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[5,5],"Size":[50,10]},
					"UiText":{"Text":"Score","Size":5,"Wrap":false}}}},
				{"method":"entity.create","params":{"name":"GameOver","parent":{"$ref":"0.entity.id"},"active":false,"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[10,20],"Size":[40,20]},"UiImage":{}}}},
				{"method":"entity.create","params":{"name":"Title","parent":{"$ref":"2.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[0,2],"Size":[40,8]},
					"UiText":{"Text":"GAME OVER","Size":5,"Alignment":"Center","Wrap":false}}}},
				{"method":"entity.create","params":{"name":"Pause","active":false,"components":{"UiCanvas":{"SortOrder":1}}}},
				{"method":"entity.create","params":{"name":"Resume","parent":{"$ref":"4.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[30,10]}}}}]})"))
					.has_value());
			const Json size{ { "format", "Json" }, { "width", 200 }, { "height", 100 } };
			const auto namesOf = [](const Json& elements)
			{
				std::vector<std::string> names;
				for (const Json& element : elements)
					names.push_back(JsonReader(element["name"]).ReadString().value_or(std::string()));
				return names;
			};
			const auto byName = [](const Json& elements)
			{
				std::map<std::string, Json> entries;
				for (const Json& element : elements)
					entries[JsonReader(element["name"]).ReadString().value_or(std::string())] = element;
				return entries;
			};

			// By default only the active canvas and element are listed, both active.
			Result<Json> active = setup.Call("ui.tree", size);
			REQUIRE_MESSAGE(active.has_value(), active.error().ToString());
			CHECK(namesOf((*active)["elements"]) == std::vector<std::string>{ "Hud", "Score" });
			for (Json& element : (*active)["elements"])
				CHECK(element["active"] == Json(true));
			const Json revision = (*active)["scene"]["revision"];

			// includeInactive lists the panel, its title, the inactive canvas and its element, in draw order, laid out and
			// measured as if active.
			Json inactiveParams = size;
			inactiveParams["includeInactive"] = true;
			Result<Json> listed = setup.Call("ui.tree", inactiveParams);
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			CHECK(namesOf((*listed)["elements"]) == std::vector<std::string>{ "Hud", "Score", "GameOver", "Title", "Pause", "Resume" });
			std::map<std::string, Json> entries = byName((*listed)["elements"]);
			for (const std::string& name : { "Hud", "Score" })
			{
				CAPTURE(name);
				CHECK(entries[name]["active"] == Json(true));
			}
			for (const std::string& name : { "GameOver", "Title", "Pause", "Resume" })
			{
				CAPTURE(name);
				CHECK(entries[name]["active"] == Json(false));
			}
			CHECK(entries["GameOver"]["rect"] == Json{ { "x", 20 }, { "y", 40 }, { "width", 80 }, { "height", 40 } });
			CHECK(entries["GameOver"]["visible"] == Json(true));
			CHECK(entries["Title"]["rect"] == Json{ { "x", 20 }, { "y", 44 }, { "width", 80 }, { "height", 16 } });
			CHECK(entries["Title"]["text"] == Json("GAME OVER"));
			CHECK(JsonReader(entries["Title"]["textBounds"]["width"]).ReadFloat().value_or(0.0f) > 0.0f);
			CHECK(JsonReader(entries["Title"]["textBounds"]["height"]).ReadFloat().value_or(0.0f) > 0.0f);
			CHECK(entries["Title"]["textOverflows"] == Json(false));
			CHECK(entries["Pause"]["rect"] == Json{ { "x", 0 }, { "y", 0 }, { "width", 200 }, { "height", 100 } });
			CHECK(entries["Resume"]["rect"] == Json{ { "x", 0 }, { "y", 0 }, { "width", 30 }, { "height", 10 } });

			// The outline marks each inactive canvas and element after its rectangle.
			Json outlineParams{ { "width", 200 }, { "height", 100 }, { "includeInactive", true } };
			Result<Json> text = setup.Call("ui.tree", outlineParams);
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			const std::vector<std::string> lines = SplitUiOutline(JsonReader((*text)["text"]).ReadString().value_or(std::string()));
			REQUIRE(lines.size() == 7);
			CHECK(lines[0].ends_with("  200x100 scene pixels  4 elements"));
			CHECK(lines[1].ends_with("  UiCanvas(sort 0, scale 2)"));
			CHECK_FALSE(lines[2].contains("inactive"));
			CHECK(lines[3].ends_with("  UiImage(none)  (20,40 80x40)  inactive"));
			CHECK(lines[4].ends_with("  UiText(\"GAME OVER\")  (20,44 80x16)  inactive"));
			CHECK(lines[5].ends_with("  UiCanvas(sort 1, scale 1)  inactive"));
			CHECK(lines[6].ends_with("  (0,0 30x10)  inactive"));

			// Only read: the edit scene's revision and the panel's flag are as before.
			Result<Json> after = setup.Call("ui.tree", size);
			REQUIRE_MESSAGE(after.has_value(), after.error().ToString());
			CHECK((*after)["scene"]["revision"] == revision);
			Result<Json> panel = setup.Call("entity.get", Json{ { "entity", "/Hud/GameOver" } });
			REQUIRE_MESSAGE(panel.has_value(), panel.error().ToString());
			CHECK((*panel)["entity"]["active"] == Json(false));

			// The play scene too: its copy is laid out at the session's scene resolution, while its own layout lists only the
			// active UI.
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }).has_value());
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 1 }, { "render", "none" } }).has_value());
			Result<Json> stateBefore = setup.Call("play.state", Json::object());
			REQUIRE_MESSAGE(stateBefore.has_value(), stateBefore.error().ToString());
			Result<Json> played = setup.Call("ui.tree", Json{ { "format", "Json" }, { "target", "play" } });
			REQUIRE_MESSAGE(played.has_value(), played.error().ToString());
			CHECK(namesOf((*played)["elements"]) == std::vector<std::string>{ "Hud", "Score" });
			Result<Json> playedInactive = setup.Call("ui.tree", Json{ { "format", "Json" }, { "target", "play" }, { "includeInactive", true } });
			REQUIRE_MESSAGE(playedInactive.has_value(), playedInactive.error().ToString());
			CHECK((*playedInactive)["width"] == (*played)["width"]);
			CHECK((*playedInactive)["height"] == (*played)["height"]);
			std::map<std::string, Json> playedEntries = byName((*playedInactive)["elements"]);
			CHECK(playedEntries["GameOver"]["active"] == Json(false));
			CHECK(playedEntries["GameOver"]["rect"] == Json{ { "x", 20 }, { "y", 40 }, { "width", 80 }, { "height", 40 } });
			// Only read in the session as well (the milestone review): its tick and state hash, which cover the scene, the
			// Random state, the id draws and the ui block, are as before.
			Result<Json> stateAfter = setup.Call("play.state", Json::object());
			REQUIRE_MESSAGE(stateAfter.has_value(), stateAfter.error().ToString());
			CHECK((*stateAfter)["tick"] == (*stateBefore)["tick"]);
			CHECK((*stateAfter)["stateHash"] == (*stateBefore)["stateHash"]);
			CHECK_FALSE(JsonReader((*stateBefore)["stateHash"]).ReadString().value_or(std::string()).empty());
			REQUIRE(setup.Call("play.stop", Json::object()).has_value());

			// Activated, the panel, its title and the canvas's element land where includeInactive laid them out.
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Show","ops":[
				{"method":"entity.update","params":{"entity":"/Hud/GameOver","active":true}},
				{"method":"entity.update","params":{"entity":"/Pause","active":true}}]})"))
					.has_value());
			Result<Json> shown = setup.Call("ui.tree", size);
			REQUIRE_MESSAGE(shown.has_value(), shown.error().ToString());
			std::map<std::string, Json> shownEntries = byName((*shown)["elements"]);
			for (const std::string& name : { "GameOver", "Title", "Pause", "Resume" })
			{
				CAPTURE(name);
				CHECK(shownEntries[name]["active"] == Json(true));
				CHECK(shownEntries[name]["rect"] == entries[name]["rect"]);
				CHECK(shownEntries[name]["textBounds"] == entries[name]["textBounds"]);
				CHECK(shownEntries[name]["textOverflows"] == entries[name]["textOverflows"]);
			}
		}

		// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3H): rotation is the chain's sum, corners are where the
		// turn draws the rectangle (rect stays unturned), mask names the nearest mask's element; the outline's short forms.
		TEST_CASE("UiMethods: ui.tree reports an element's rotation, its turned corners and its mask")
		{
			Test::AutomationFixture setup("UiTreeRotationMask");
			REQUIRE(setup.Call("edit.batch", ParseUiMethodJson(R"({"label":"Ui","ops":[
				{"method":"entity.create","params":{"name":"Hud","components":{"UiCanvas":{}}}},
				{"method":"entity.create","params":{"name":"Dial","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Position":[100,50],"Size":[40,20]},"UiRotation":{"Angle":90}}}},
				{"method":"entity.create","params":{"name":"Needle","parent":{"$ref":"1.entity.id"},"components":{
					"UiRect":{"Size":[10,4]},"UiRotation":{"Angle":45},"UiImage":{}}}},
				{"method":"entity.create","params":{"name":"Round","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Size":[50,50]},"UiMask":{"Shape":"Ellipse"}}}},
				{"method":"entity.create","params":{"name":"Dot","parent":{"$ref":"3.entity.id"},"components":{
					"UiRect":{"Size":[10,10]},"UiImage":{}}}},
				{"method":"entity.create","params":{"name":"Shape","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"AnchorMin":[0,0],"AnchorMax":[0,0],"Pivot":[0,0],"Position":[150,0],"Size":[8,8]},"UiImage":{},
					"UiMask":{"Shape":"Image","ShowGraphic":false}}}},
				{"method":"entity.create","params":{"name":"Spin","parent":{"$ref":"0.entity.id"},"components":{
					"UiRect":{"Size":[10,10]},"UiRotation":{"Angle":3e38}}}},
				{"method":"entity.create","params":{"name":"Spun","parent":{"$ref":"6.entity.id"},"components":{
					"UiRect":{"Size":[10,10]},"UiRotation":{"Angle":3e38}}}}]})"))
					.has_value());
			const Scene& scene = setup.GetEditor().GetScene();
			Result<Json> listed = setup.Call("ui.tree", Json{ { "format", "Json" }, { "width", 200 }, { "height", 100 } });
			REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
			std::map<std::string, Json> byName;
			for (const Json& element : (*listed)["elements"])
				byName[JsonReader(element["name"]).ReadString().value_or(std::string())] = element;
			const auto point = [](double x, double y)
			{
				return Json::array({ x, y });
			};
			// The dial over [80, 120] x [40, 60], turned a quarter turn about its centre (100, 50): rect stays unturned.
			CHECK(byName["Dial"]["rect"] == Json{ { "x", 80.0 }, { "y", 40.0 }, { "width", 40.0 }, { "height", 20.0 } });
			CHECK(byName["Dial"]["rotation"] == 90.0);
			CHECK(byName["Dial"]["corners"] == Json::array({ point(110.0, 30.0), point(110.0, 70.0), point(90.0, 70.0), point(90.0, 30.0) }));
			CHECK(byName["Dial"]["mask"] == "");
			// The needle turns with the dial and by its own 45 degrees.
			CHECK(byName["Needle"]["rotation"] == 135.0);
			CHECK(byName["Needle"]["corners"].size() == 4);
			// Unturned: the corners are the rectangle's.
			CHECK(byName["Round"]["rotation"] == 0.0);
			CHECK(byName["Round"]["corners"] == Json::array({ point(0.0, 0.0), point(50.0, 0.0), point(50.0, 50.0), point(0.0, 50.0) }));
			CHECK(byName["Round"]["mask"] == "");
			CHECK(byName["Dot"]["mask"] == scene.FindEntityByPath("/Hud/Round").GetUUID().ToString());
			CHECK(byName["Hud"]["corners"].empty());
			// Two angles of 3e38 sum past a float's range: the sum, in double, is given as its exact remainder of 360, so the
			// listing stays finite and serializable.
			CHECK(byName["Spin"]["rotation"] == static_cast<double>(3.0e38f));
			CHECK(byName["Spun"]["rotation"] == static_cast<double>(static_cast<float>(std::fmod(2.0 * static_cast<double>(3.0e38f), 360.0))));

			Result<Json> text = setup.Call("ui.tree", Json{ { "width", 200 }, { "height", 100 } });
			REQUIRE(text.has_value());
			const std::string outline = JsonReader((*text)["text"]).ReadString().value_or(std::string());
			CHECK(outline.contains("UiRotation(90)"));
			CHECK(outline.contains("UiRotation(45) UiImage("));
			CHECK(outline.contains("UiMask(Ellipse)"));
			CHECK(outline.contains("UiMask(Image, hidden)"));
		}
	}

}
