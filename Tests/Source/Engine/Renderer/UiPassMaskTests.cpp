#include "TestsPCH.h"

#include "Engine/Renderer/UiPass.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FontData.h"
#include "Engine/Asset/SpriteSheetData.h"
#include "Engine/Asset/TextureData.h"
#include "Support/InMemoryAssetManager.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// The Ui pass's turns and masks (M58, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3E): each item planned in its
// own frame, its runs carrying its transform and its nearest mask (the list's masks resolved into the plan's), and a World
// canvas's turned or masked item kept whole with its clip for the masked pipelines. Its own file beside UiPassTests.cpp.

namespace Engine {

	namespace {

		constexpr AssetHandle MaskTexture{ 0x58A1 };
		constexpr AssetHandle MaskSheet{ 0x58A2 };
		constexpr AssetHandle MaskFont{ 0x58A3 };

		// A `width` x `height` opaque white sRGB texture, one level.
		Ref<TextureData> MakeMaskTexture(uint32_t width, uint32_t height)
		{
			auto texture = CreateRef<TextureData>();
			texture->Format = TextureFormat::RGBA8Srgb;
			texture->Width = width;
			texture->Height = height;
			texture->Mips = { TextureMip{ .Width = width, .Height = height, .Offset = 0, .Size = static_cast<uint64_t>(width) * height * 4 } };
			texture->Pixels.assign(static_cast<size_t>(width) * height * 4, std::byte{ 255 });
			REQUIRE(ValidateTextureData(*texture).has_value());
			return texture;
		}

		// A sheet of the 16 x 8 texture: frame 0 its right half, frame 1 its left half.
		Ref<SpriteSheetData> MakeMaskSheet()
		{
			auto sheet = CreateRef<SpriteSheetData>();
			sheet->Texture = TypedAssetHandle<AssetType::Texture>(MaskTexture);
			sheet->Frames = {
				SpriteFrame{ .Rect = SpriteRect{ .X = 8, .Y = 0, .Width = 8, .Height = 8 } },
				SpriteFrame{ .Rect = SpriteRect{ .X = 0, .Y = 0, .Width = 8, .Height = 8 } },
			};
			return sheet;
		}

		// A font of two glyphs, 'A' and 'B', each half an em wide.
		Ref<FontData> MakeMaskFont()
		{
			auto font = CreateRef<FontData>();
			font->Ascent = 0.8f;
			font->Descent = -0.2f;
			font->AtlasWidth = 4;
			font->AtlasHeight = 4;
			font->AtlasPixels.assign(16, std::byte{ 0 });
			font->Glyphs = {
				FontGlyph{ .Codepoint = 'A', .Advance = 0.5f, .PlaneMin = glm::vec2(0.0f), .PlaneMax = glm::vec2(0.5f, 0.7f), .AtlasMin = glm::vec2(0.0f), .AtlasMax = glm::vec2(0.5f) },
				FontGlyph{ .Codepoint = 'B', .Advance = 0.5f, .PlaneMin = glm::vec2(0.0f), .PlaneMax = glm::vec2(0.5f, 0.7f), .AtlasMin = glm::vec2(0.5f), .AtlasMax = glm::vec2(1.0f) },
			};
			REQUIRE(ValidateFontData(*font).has_value());
			return font;
		}

		void PublishMaskAssets(Test::InMemoryAssetManager& assets)
		{
			assets.Publish(MaskTexture, MakeMaskTexture(16, 8));
			assets.Publish(MaskSheet, MakeMaskSheet());
			assets.Publish(MaskFont, MakeMaskFont());
			assets.Publish(BuiltinAssetHandles::DefaultFont, MakeMaskFont());
		}

		// A quarter turn clockwise about (50, 50).
		UiTransform MakeQuarterTurn()
		{
			return UiTransform{ .X = glm::vec2(0.0f, 1.0f), .Y = glm::vec2(-1.0f, 0.0f), .Offset = glm::vec2(100.0f, 0.0f) };
		}

		UiDrawItem MakeMaskImage(glm::vec2 min, glm::vec2 max, const UiTransform& transform = {}, uint32_t mask = UiNoMask)
		{
			return UiDrawItem{ .Kind = UiDrawKind::Image, .Min = min, .Max = max, .Transform = transform, .Mask = mask };
		}

		UiDrawItem MakeMaskText(glm::vec2 min, glm::vec2 max, const UiTransform& transform = {}, uint32_t mask = UiNoMask)
		{
			return UiDrawItem{ .Kind = UiDrawKind::Text, .Min = min, .Max = max, .Text = "AB", .Font = MaskFont, .FontSize = 10.0f, .Transform = transform, .Mask = mask };
		}

	}

	TEST_SUITE("Renderer")
	{
		// The list's masks resolve once each, in the order the items first name them: an Ellipse as is, an Image's sheet frame
		// to its texture rectangle, a raw image's texture to its UvRect, an Image whose texture does not load to a Rectangle.
		TEST_CASE("UiPass: a run takes its item's turn and nearest mask, and splits where either changes")
		{
			Test::InMemoryAssetManager assets;
			PublishMaskAssets(assets);
			const UiTransform turn = MakeQuarterTurn();
			UiDrawList list;
			list.Masks.push_back(UiDrawMask{ .Element = UUID(1), .Shape = UiDrawMaskShape::Ellipse, .Min = glm::vec2(0.0f), .Max = glm::vec2(100.0f), .Transform = turn });
			list.Masks.push_back(UiDrawMask{ .Element = UUID(2), .Shape = UiDrawMaskShape::Image, .Min = glm::vec2(10.0f), .Max = glm::vec2(90.0f), .Sheet = MaskSheet, .Frame = 0 });
			list.Masks.push_back(UiDrawMask{ .Element = UUID(3), .Shape = UiDrawMaskShape::Image, .Max = glm::vec2(8.0f), .Texture = MaskTexture, .UvRect = glm::vec4(0.25f, 0.5f, 0.5f, 0.25f) });
			list.Masks.push_back(UiDrawMask{ .Element = UUID(4), .Shape = UiDrawMaskShape::Image, .Max = glm::vec2(8.0f), .Sheet = MaskSheet, .Frame = 7 });
			list.Items = {
				MakeMaskImage(glm::vec2(0.0f), glm::vec2(10.0f)),
				MakeMaskImage(glm::vec2(10.0f), glm::vec2(20.0f), turn),
				MakeMaskImage(glm::vec2(20.0f), glm::vec2(30.0f), turn),
				MakeMaskImage(glm::vec2(30.0f), glm::vec2(40.0f), turn, 1),
				MakeMaskImage(glm::vec2(40.0f), glm::vec2(50.0f), turn, 0),
				MakeMaskText(glm::vec2(40.0f), glm::vec2(90.0f), turn, 0),
				MakeMaskImage(glm::vec2(50.0f), glm::vec2(60.0f), {}, 2),
				MakeMaskImage(glm::vec2(60.0f), glm::vec2(70.0f), {}, 3),
				MakeMaskImage(glm::vec2(70.0f), glm::vec2(80.0f), {}, 1),
			};

			const UiPassPlan plan = PlanUiPass(list, assets);
			// Each quad in its item's own frame: its unturned rectangle.
			REQUIRE(plan.Quads.size() == 8);
			CHECK(plan.Quads[1].Min == glm::vec2(10.0f));
			CHECK(plan.Quads[1].Max == glm::vec2(20.0f));
			// The masks in the order first named: list 1 (the sheet frame), list 0 (the Ellipse), list 2 (the raw texture),
			// list 3 (a frame the sheet lacks: a Rectangle).
			REQUIRE(plan.Masks.size() == 4);
			CHECK(plan.Masks[0]
				== UiPassMask{ .Shape = UiDrawMaskShape::Image,
					.Min = glm::vec2(10.0f),
					.Max = glm::vec2(90.0f),
					.Texture = MaskTexture,
					.TexCoordMin = glm::vec2(0.5f, 0.0f),
					.TexCoordMax = glm::vec2(1.0f, 1.0f) });
			CHECK(plan.Masks[1] == UiPassMask{ .Shape = UiDrawMaskShape::Ellipse, .Min = glm::vec2(0.0f), .Max = glm::vec2(100.0f), .Transform = turn });
			CHECK(plan.Masks[2]
				== UiPassMask{ .Shape = UiDrawMaskShape::Image,
					.Max = glm::vec2(8.0f),
					.Texture = MaskTexture,
					.TexCoordMin = glm::vec2(0.25f, 0.5f),
					.TexCoordMax = glm::vec2(0.75f, 0.75f) });
			CHECK(plan.Masks[3] == UiPassMask{ .Shape = UiDrawMaskShape::Rectangle, .Max = glm::vec2(8.0f) });

			// Runs: the plain quad; the two turned quads together; then a run wherever the mask or the turn changes, the text's
			// glyphs in a run of its turn and mask.
			REQUIRE(plan.Runs.size() == 8);
			CHECK(plan.Runs[0] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 0, .Count = 1 });
			CHECK(plan.Runs[1] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 1, .Count = 2, .Transform = turn });
			CHECK(plan.Runs[2] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 3, .Count = 1, .Transform = turn, .Mask = 0 });
			CHECK(plan.Runs[3] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 4, .Count = 1, .Transform = turn, .Mask = 1 });
			CHECK(plan.Runs[4].Kind == UiPassRunKind::Glyphs);
			CHECK(plan.Runs[4].Count == 2);
			CHECK(plan.Runs[4].Transform == turn);
			CHECK(plan.Runs[4].Mask == 1u);
			CHECK(plan.Runs[5] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 5, .Count = 1, .Mask = 2 });
			CHECK(plan.Runs[6] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 6, .Count = 1, .Mask = 3 });
			CHECK(plan.Runs[7] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 7, .Count = 1, .Mask = 0 });
			CHECK(plan.DrawnItems == 9);
			// An item naming a mask the list does not hold draws unmasked.
			list.Items = { MakeMaskImage(glm::vec2(0.0f), glm::vec2(10.0f), {}, 9) };
			const UiPassPlan unknown = PlanUiPass(list, assets);
			REQUIRE(unknown.Runs.size() == 1);
			CHECK(unknown.Runs[0].Mask == UiNoMask);
			CHECK(unknown.Masks.empty());
		}

		// An unturned, unmasked item of a World canvas is still cut on the CPU; a turned or a masked one keeps its quads and
		// glyphs whole, its runs clipped to its clip within the canvas's rectangle, in the canvas's pixels.
		TEST_CASE("UiPass: a World canvas's turned item keeps its clip for the masked pipelines instead of the CPU cut")
		{
			Test::InMemoryAssetManager assets;
			PublishMaskAssets(assets);
			const UiTransform turn = MakeQuarterTurn();
			UiDrawList list;
			list.WorldCanvases.push_back(UiWorldCanvas{ .Canvas = UUID(0xB0A2D), .Size = glm::uvec2(64, 32) });
			list.Masks.push_back(UiDrawMask{ .Element = UUID(1), .Shape = UiDrawMaskShape::Ellipse, .Max = glm::vec2(64.0f, 32.0f) });
			const UiClipRect clip{ .MinX = -100, .MinY = -100, .MaxX = 100, .MaxY = 12 };
			// Turned, past the canvas's left edge and the clip's bottom: whole, clipped to [0, 64) x [0, 12).
			UiDrawItem turned = MakeMaskImage(glm::vec2(-8.0f, 4.0f), glm::vec2(24.0f, 20.0f), turn);
			turned.Clipped = true;
			turned.Clip = clip;
			turned.WorldCanvas = 0;
			// Masked, unclipped: whole, clipped to the canvas, [0, 64) x [0, 32).
			UiDrawItem masked = MakeMaskImage(glm::vec2(-8.0f, 4.0f), glm::vec2(24.0f, 20.0f), {}, 0);
			masked.WorldCanvas = 0;
			// Neither: cut as before C22.3's rule.
			UiDrawItem plain = MakeMaskImage(glm::vec2(-8.0f, 4.0f), glm::vec2(24.0f, 20.0f));
			plain.Clipped = true;
			plain.Clip = clip;
			plain.WorldCanvas = 0;
			// A turned text with the same clip: its glyphs whole, in a glyph run with that clip.
			UiDrawItem text = MakeMaskText(glm::vec2(-8.0f, 0.0f), glm::vec2(64.0f, 32.0f), turn, 0);
			text.Clipped = true;
			text.Clip = clip;
			text.WorldCanvas = 0;
			// Turned, but its clip lies outside the canvas: nothing.
			UiDrawItem away = MakeMaskImage(glm::vec2(0.0f), glm::vec2(8.0f), turn);
			away.Clipped = true;
			away.Clip = UiClipRect{ .MinX = 70, .MinY = 0, .MaxX = 90, .MaxY = 8 };
			away.WorldCanvas = 0;
			list.Items = { turned, masked, plain, text, away };

			const UiPassPlan plan = PlanUiPass(list, assets);
			REQUIRE(plan.Quads.size() == 3);
			CHECK(plan.Quads[0]
				== UiPassQuad{ .Min = glm::vec2(-8.0f, 4.0f), .Max = glm::vec2(24.0f, 20.0f), .TexCoordMin = glm::vec2(0.0f), .TexCoordMax = glm::vec2(1.0f), .WorldCanvas = 0 });
			CHECK(plan.Quads[1].Min == glm::vec2(-8.0f, 4.0f));
			CHECK(plan.Quads[1].Max == glm::vec2(24.0f, 20.0f));
			// The plain item is cut to [0, 4] to [24, 12].
			CHECK(plan.Quads[2].Min == glm::vec2(0.0f, 4.0f));
			CHECK(plan.Quads[2].Max == glm::vec2(24.0f, 12.0f));
			REQUIRE(plan.Runs.size() == 4);
			CHECK(plan.Runs[0]
				== UiPassRun{ .Kind = UiPassRunKind::Quads,
					.First = 0,
					.Count = 1,
					.Clipped = true,
					.Clip = UiClipRect{ .MinX = 0, .MinY = 0, .MaxX = 64, .MaxY = 12 },
					.WorldCanvas = 0,
					.Transform = turn });
			CHECK(plan.Runs[1]
				== UiPassRun{ .Kind = UiPassRunKind::Quads,
					.First = 1,
					.Count = 1,
					.Clipped = true,
					.Clip = UiClipRect{ .MinX = 0, .MinY = 0, .MaxX = 64, .MaxY = 32 },
					.WorldCanvas = 0,
					.Mask = 0 });
			CHECK(plan.Runs[2] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 2, .Count = 1, .WorldCanvas = 0 });
			CHECK(plan.Runs[3].Kind == UiPassRunKind::Glyphs);
			CHECK(plan.Runs[3].Count == 2);
			CHECK(plan.Runs[3].Clipped);
			CHECK(plan.Runs[3].Clip == UiClipRect{ .MinX = 0, .MinY = 0, .MaxX = 64, .MaxY = 12 });
			CHECK(plan.Runs[3].Transform == turn);
			CHECK(plan.Runs[3].Mask == 0u);
			CHECK(plan.Runs[3].WorldCanvas == 0u);
			// Whole: the text's first glyph starts at its rectangle's left edge, outside the canvas.
			REQUIRE(plan.Glyphs.size() == 2);
			CHECK(plan.Glyphs[0].Min.x == -8.0f);
			CHECK(plan.DrawnItems == 4);
		}
	}

}
