#include "TestsPCH.h"

#include "Engine/Renderer/UiPass.h"

#include "Engine/Asset/AssetDiagnostic.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FontData.h"
#include "Engine/Asset/SpriteSheetData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/QuadBatcher.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneTargetFormats.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiImageComponent.h"
#include "Engine/Scene/Components/UiMaskComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Components/UiRotationComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/UiExtraction.h"
#include "Engine/Scene/UiLayout.h"
#include "Shared/ViewConstants.h"
#include "Support/DeviceLossTest.h"
#include "Support/ExpectLog.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

// The Ui pass's turns and masks (M58, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decisions 3E and 3F): each item
// planned in its own frame, its runs carrying its transform and its nearest mask (the list's masks resolved into the plan's),
// a World canvas's turned or masked item kept whole with its clip for the masked pipelines; and, on the GPU, the turned
// quads and glyphs, the masked twins' coverage over the shapes and clips, the view's mask buffer and its recovery. Its own
// file beside UiPassTests.cpp.

namespace Engine {

	namespace {

		constexpr AssetHandle MaskTexture{ 0x58A1 };
		constexpr AssetHandle MaskSheet{ 0x58A2 };
		constexpr AssetHandle MaskFont{ 0x58A3 };
		constexpr AssetHandle AlphaTexture{ 0x58A4 };
		constexpr AssetHandle AlphaSheet{ 0x58A5 };
		constexpr AssetHandle SolidFont{ 0x58A6 };

		// The texel (x, y) of the mask test texture: distinct bytes everywhere, opaque.
		glm::u8vec4 MakeMaskTexel(uint32_t x, uint32_t y)
		{
			return glm::u8vec4(static_cast<uint8_t>(40 + 12 * x), static_cast<uint8_t>(30 + 25 * y), static_cast<uint8_t>(200 - 7 * (x + y)), 255);
		}

		// A `width` x `height` sRGB texture of `texel`, one level.
		template<typename Texel>
		Ref<TextureData> MakeMaskTexture(uint32_t width, uint32_t height, const Texel& texel)
		{
			auto texture = CreateRef<TextureData>();
			texture->Format = TextureFormat::RGBA8Srgb;
			texture->Width = width;
			texture->Height = height;
			texture->Mips = { TextureMip{ .Width = width, .Height = height, .Offset = 0, .Size = static_cast<uint64_t>(width) * height * 4 } };
			for (uint32_t y = 0; y < height; ++y)
			{
				for (uint32_t x = 0; x < width; ++x)
				{
					const glm::u8vec4 value = texel(x, y);
					for (glm::length_t channel = 0; channel < 4; ++channel)
						texture->Pixels.push_back(std::byte{ value[channel] });
				}
			}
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

		// A font of two glyphs, 'A' and 'B', each half an em wide; `solid` fills its atlas inside the outline (255), so a glyph
		// draws a solid block.
		Ref<FontData> MakeMaskFont(bool solid = false)
		{
			auto font = CreateRef<FontData>();
			font->Ascent = 0.8f;
			font->Descent = -0.2f;
			font->AtlasWidth = 4;
			font->AtlasHeight = 4;
			font->AtlasPixels.assign(16, std::byte{ solid ? uint8_t{ 255 } : uint8_t{ 0 } });
			font->Glyphs = {
				FontGlyph{ .Codepoint = 'A', .Advance = 0.5f, .PlaneMin = glm::vec2(0.0f), .PlaneMax = glm::vec2(0.5f, 0.7f), .AtlasMin = glm::vec2(0.0f), .AtlasMax = glm::vec2(0.5f) },
				FontGlyph{ .Codepoint = 'B', .Advance = 0.5f, .PlaneMin = glm::vec2(0.0f), .PlaneMax = glm::vec2(0.5f, 0.7f), .AtlasMin = glm::vec2(0.5f), .AtlasMax = glm::vec2(1.0f) },
			};
			REQUIRE(ValidateFontData(*font).has_value());
			return font;
		}

		// The mask assets: the 16 x 8 texture of MakeMaskTexel and its sheet; a 16 x 16 texture opaque red on its left half and
		// clear on its right, with a sheet of one frame over all of it; the two-glyph font, and its solid twin.
		void PublishMaskAssets(Test::InMemoryAssetManager& assets)
		{
			assets.Publish(MaskTexture, MakeMaskTexture(16, 8, [](uint32_t x, uint32_t y)
			{
				return MakeMaskTexel(x, y);
			}));
			assets.Publish(MaskSheet, MakeMaskSheet());
			assets.Publish(AlphaTexture, MakeMaskTexture(16, 16, [](uint32_t x, uint32_t /*y*/)
			{
				return x < 8 ? glm::u8vec4(255, 0, 0, 255) : glm::u8vec4(0);
			}));
			auto alphaSheet = CreateRef<SpriteSheetData>();
			alphaSheet->Texture = TypedAssetHandle<AssetType::Texture>(AlphaTexture);
			alphaSheet->Frames = { SpriteFrame{ .Rect = SpriteRect{ .X = 0, .Y = 0, .Width = 16, .Height = 16 } } };
			assets.Publish(AlphaSheet, alphaSheet);
			assets.Publish(MaskFont, MakeMaskFont());
			assets.Publish(SolidFont, MakeMaskFont(true));
			assets.Publish(BuiltinAssetHandles::DefaultFont, MakeMaskFont());
		}

		// A rectangle at `position` of `size` from its parent's top-left corner.
		UiRectComponent MakeMaskRect(glm::vec2 position, glm::vec2 size)
		{
			return UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(0.0f), .Pivot = glm::vec2(0.0f), .Position = position, .Size = size };
		}

		// The red, green and blue bytes of `image`'s pixel (x, y).
		glm::ivec3 GetMaskPixel(const Image& image, uint32_t x, uint32_t y)
		{
			return glm::ivec3(Test::SceneRendererIntegrationFixture::Channel(image, x, y, 0), Test::SceneRendererIntegrationFixture::Channel(image, x, y, 1),
				Test::SceneRendererIntegrationFixture::Channel(image, x, y, 2));
		}

		// A quarter turn clockwise about `pivot`: X = (0, 1), Y = (-1, 0), and the offset that keeps the pivot in place.
		UiTransform MakeQuarterTurnAbout(glm::vec2 pivot)
		{
			return UiTransform{ .X = glm::vec2(0.0f, 1.0f), .Y = glm::vec2(-1.0f, 0.0f), .Offset = glm::vec2(pivot.x + pivot.y, pivot.y - pivot.x) };
		}

		// A quarter turn clockwise about (50, 50).
		UiTransform MakeQuarterTurn()
		{
			return MakeQuarterTurnAbout(glm::vec2(50.0f));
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
		// to its texture rectangle, a raw image's texture to its UvRect, an Image naming a frame its sheet lacks to a Rectangle.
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

		// An Image mask whose image does not resolve masks by its rectangle: a sheet that does not load, a sheet without a
		// texture, a raw texture that does not load and a non-finite UvRect each plan as a Rectangle with the mask's rectangle
		// and transform; the assets that do not load are reported once each.
		TEST_CASE("UiPass: an Image mask whose image does not resolve plans as a Rectangle")
		{
			Test::InMemoryAssetManager assets;
			PublishMaskAssets(assets);
			constexpr AssetHandle MissingSheet{ 0x58AE };
			constexpr AssetHandle MissingTexture{ 0x58AF };
			constexpr AssetHandle BareSheet{ 0x58B0 };
			auto bare = CreateRef<SpriteSheetData>();
			bare->Frames = { SpriteFrame{ .Rect = SpriteRect{ .X = 0, .Y = 0, .Width = 8, .Height = 8 } } };
			assets.Publish(BareSheet, bare);
			const UiTransform turn = MakeQuarterTurn();
			const float nan = std::numeric_limits<float>::quiet_NaN();
			UiDrawList list;
			list.Masks.push_back(UiDrawMask{ .Element = UUID(1), .Shape = UiDrawMaskShape::Image, .Min = glm::vec2(1.0f), .Max = glm::vec2(9.0f), .Transform = turn, .Sheet = MissingSheet });
			list.Masks.push_back(UiDrawMask{ .Element = UUID(2), .Shape = UiDrawMaskShape::Image, .Min = glm::vec2(2.0f), .Max = glm::vec2(10.0f), .Sheet = BareSheet });
			list.Masks.push_back(UiDrawMask{ .Element = UUID(3), .Shape = UiDrawMaskShape::Image, .Min = glm::vec2(3.0f), .Max = glm::vec2(11.0f), .Transform = turn, .Texture = MissingTexture });
			list.Masks.push_back(UiDrawMask{ .Element = UUID(4), .Shape = UiDrawMaskShape::Image, .Min = glm::vec2(4.0f), .Max = glm::vec2(12.0f), .Texture = MaskTexture, .UvRect = glm::vec4(nan, 0.0f, 1.0f, 1.0f) });
			for (uint32_t mask = 0; mask < 4; ++mask)
				list.Items.push_back(MakeMaskImage(glm::vec2(0.0f), glm::vec2(8.0f), {}, mask));
			Test::ExpectLog missing(LogLevel::Error, std::string(AssetMissingCode));

			const UiPassPlan plan = PlanUiPass(list, assets);
			REQUIRE(plan.Masks.size() == 4);
			CHECK(plan.Masks[0] == UiPassMask{ .Shape = UiDrawMaskShape::Rectangle, .Min = glm::vec2(1.0f), .Max = glm::vec2(9.0f), .Transform = turn });
			CHECK(plan.Masks[1] == UiPassMask{ .Shape = UiDrawMaskShape::Rectangle, .Min = glm::vec2(2.0f), .Max = glm::vec2(10.0f) });
			CHECK(plan.Masks[2] == UiPassMask{ .Shape = UiDrawMaskShape::Rectangle, .Min = glm::vec2(3.0f), .Max = glm::vec2(11.0f), .Transform = turn });
			CHECK(plan.Masks[3] == UiPassMask{ .Shape = UiDrawMaskShape::Rectangle, .Min = glm::vec2(4.0f), .Max = glm::vec2(12.0f) });
			// The images themselves still draw, each masked by its rectangle.
			CHECK(plan.DrawnItems == 4);
			REQUIRE(plan.Runs.size() == 4);
			for (uint32_t run = 0; run < 4; ++run)
				CHECK(plan.Runs[run].Mask == run);
			CHECK(missing.GetMatchCount() == 2);
		}

		// An unturned, unmasked item of a World canvas is still cut on the CPU; a turned or a masked one keeps its quads and
		// glyphs whole, its runs clipped to its clip within the canvas's rectangle, in the canvas's pixels; one naming a mask
		// the list does not hold is unmasked and cut; CountUiMaskRecords counts two slots for each kept whole.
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
			// Naming a mask the list does not hold: unmasked, so cut as the plain item is, as on a Screen canvas.
			UiDrawItem unknown = MakeMaskImage(glm::vec2(-8.0f, 4.0f), glm::vec2(24.0f, 20.0f), {}, 9);
			unknown.Clipped = true;
			unknown.Clip = clip;
			unknown.WorldCanvas = 0;
			list.Items = { turned, masked, plain, text, away, unknown };
			// Two slots for each turned or masked item (turned, masked, text, away), none for the plain and the unknown one.
			CHECK(CountUiMaskRecords(list) == 8);

			const UiPassPlan plan = PlanUiPass(list, assets);
			REQUIRE(plan.Quads.size() == 4);
			CHECK(plan.Quads[0]
				== UiPassQuad{ .Min = glm::vec2(-8.0f, 4.0f), .Max = glm::vec2(24.0f, 20.0f), .TexCoordMin = glm::vec2(0.0f), .TexCoordMax = glm::vec2(1.0f), .WorldCanvas = 0 });
			CHECK(plan.Quads[1].Min == glm::vec2(-8.0f, 4.0f));
			CHECK(plan.Quads[1].Max == glm::vec2(24.0f, 20.0f));
			// The plain item is cut to [0, 4] to [24, 12].
			CHECK(plan.Quads[2].Min == glm::vec2(0.0f, 4.0f));
			CHECK(plan.Quads[2].Max == glm::vec2(24.0f, 12.0f));
			REQUIRE(plan.Runs.size() == 5);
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
			// The unknown mask's item is cut like the plain one, unclipped and unmasked: it needs no slot.
			CHECK(plan.Quads[3].Min == glm::vec2(0.0f, 4.0f));
			CHECK(plan.Quads[3].Max == glm::vec2(24.0f, 12.0f));
			CHECK(plan.Runs[4] == UiPassRun{ .Kind = UiPassRunKind::Quads, .First = 3, .Count = 1, .WorldCanvas = 0 });
			CHECK(plan.DrawnItems == 5);
		}
	}

	TEST_SUITE(Test::GpuSuite)
	{
		// A quarter turn clockwise of frame 0 (8 x 8 texels) over [6, 14) x [6, 14) about its centre (10, 10): the pixel (x, y)
		// shows the texel its frame point (y + 0.5, 19.5 - x) lands in, column y - 6 and row 13 - x of the frame, exactly (the
		// point sampler at integer scale, every corner on a pixel corner).
		TEST_CASE("UiPass: a quarter-turned image at integer scale reads back its texels turned")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 32, 32);
			PublishMaskAssets(setup.Assets());
			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.Meshes.clear();
			UiDrawItem image{ .Kind = UiDrawKind::Image, .Min = glm::vec2(6.0f), .Max = glm::vec2(14.0f), .Sheet = MaskSheet, .Frame = 0 };
			image.Transform = MakeQuarterTurnAbout(glm::vec2(10.0f));
			snapshot.Ui.Items.push_back(image);
			const Image turned = setup.Render(snapshot);
			for (uint32_t y = 6; y < 14; ++y)
			{
				for (uint32_t x = 6; x < 14; ++x)
				{
					CAPTURE(x);
					CAPTURE(y);
					const glm::u8vec4 expected = MakeMaskTexel(8 + y - 6, 13 - x);
					CHECK(GetMaskPixel(turned, x, y) == glm::ivec3(expected.r, expected.g, expected.b));
				}
			}
		}

		// SolidFont's 'A' draws a solid block (an atlas inside the outline everywhere): turned a quarter turn clockwise about the
		// text's corner (8, 8), the block's centre lands where the turn takes it and the unturned centre keeps the clear.
		TEST_CASE("UiPass: a turned text draws its glyphs turned with its element")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 32, 32);
			PublishMaskAssets(setup.Assets());
			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.Meshes.clear();
			const Image clear = setup.Render(snapshot);
			const UiDrawItem text{ .Kind = UiDrawKind::Text, .Min = glm::vec2(8.0f), .Max = glm::vec2(24.0f), .Color = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f), .Text = "A", .Font = SolidFont, .FontSize = 10.0f, .Wrap = false };
			// Where the plan lays the glyph out: its block's centre, unturned and turned.
			UiDrawList list;
			list.Items.push_back(text);
			const UiPassPlan plan = PlanUiPass(list, setup.Assets());
			REQUIRE(plan.Glyphs.size() == 1);
			const glm::vec2 centre = (plan.Glyphs[0].Min + plan.Glyphs[0].Max) * 0.5f;
			const UiTransform turn = MakeQuarterTurnAbout(glm::vec2(8.0f));
			const glm::uvec2 straightPixel(glm::floor(centre));
			const glm::uvec2 turnedPixel(glm::floor(turn.Apply(centre)));
			snapshot.Ui.Items.push_back(text);
			snapshot.FrameIndex += 1;
			const Image straight = setup.Render(snapshot);
			snapshot.Ui.Items.back().Transform = turn;
			snapshot.FrameIndex += 1;
			const Image turned = setup.Render(snapshot);
			CHECK(GetMaskPixel(straight, straightPixel.x, straightPixel.y) == glm::ivec3(0, 255, 0));
			CHECK(GetMaskPixel(straight, turnedPixel.x, turnedPixel.y) == GetMaskPixel(clear, turnedPixel.x, turnedPixel.y));
			CHECK(GetMaskPixel(turned, turnedPixel.x, turnedPixel.y) == glm::ivec3(0, 255, 0));
			CHECK(GetMaskPixel(turned, straightPixel.x, straightPixel.y) == GetMaskPixel(clear, straightPixel.x, straightPixel.y));
		}

		// A white rectangle over the whole 32 x 32 view under an Ellipse mask over the same square: a pixel whose centre lies more
		// than a pixel inside the inscribed circle (radius 16) draws white, one more than a pixel outside keeps the view's clear,
		// and the pixels between, the soft edge, take part of the white somewhere.
		TEST_CASE("UiPass: an Ellipse mask draws inside its ellipse only, with a one-pixel soft edge")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 32, 32);
			PublishMaskAssets(setup.Assets());
			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.Meshes.clear();
			const Image clear = setup.Render(snapshot);
			snapshot.Ui.Masks.push_back(UiDrawMask{ .Element = UUID(1), .Shape = UiDrawMaskShape::Ellipse, .Max = glm::vec2(32.0f) });
			snapshot.Ui.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Image, .Max = glm::vec2(32.0f), .Mask = 0 });
			snapshot.FrameIndex += 1;
			const Image masked = setup.Render(snapshot);
			uint32_t soft = 0;
			for (uint32_t y = 0; y < 32; ++y)
			{
				for (uint32_t x = 0; x < 32; ++x)
				{
					CAPTURE(x);
					CAPTURE(y);
					const double dx = x + 0.5 - 16.0;
					const double dy = y + 0.5 - 16.0;
					const double distance = std::sqrt(dx * dx + dy * dy) - 16.0;
					const glm::ivec3 value = GetMaskPixel(masked, x, y);
					const glm::ivec3 background = GetMaskPixel(clear, x, y);
					if (distance < -1.0)
						CHECK(value == glm::ivec3(255));
					else if (distance > 1.0)
						CHECK(value == background);
					else if (value != glm::ivec3(255) && value != background)
						++soft;
				}
			}
			CHECK(soft > 0);

			// A solid text under an off-centre Ellipse mask over the view's top half (centre (16, 8), half-axes 16 and 8): its
			// glyph block, x 8 to 24 and y about 7 to 30, draws its colour inside the ellipse and nothing below it, so a mask
			// mirrored about the view's middle (the screen-glyph rows' sign) fails both checks.
			RenderSnapshot text = setup.Snapshot();
			text.Meshes.clear();
			text.FrameIndex = snapshot.FrameIndex + 1;
			text.Ui.Masks.push_back(UiDrawMask{ .Element = UUID(2), .Shape = UiDrawMaskShape::Ellipse, .Max = glm::vec2(32.0f, 16.0f) });
			text.Ui.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Text,
				.Min = glm::vec2(8.0f, 4.0f),
				.Max = glm::vec2(32.0f),
				.Color = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f),
				.Text = "A",
				.Font = SolidFont,
				.FontSize = 32.0f,
				.Wrap = false,
				.Mask = 0 });
			const Image lettered = setup.Render(text);
			CHECK(GetMaskPixel(lettered, 16, 10) == glm::ivec3(0, 255, 0));
			CHECK(GetMaskPixel(lettered, 16, 22) == GetMaskPixel(clear, 16, 22));
		}

		// A Rectangle mask turned 10 degrees whose turned rectangle covers frame 0's image over [6, 14) x [6, 14) by more than a
		// pixel: the masked pipeline's coverage is exactly 1 there, so the image is the unmasked one, byte for byte.
		TEST_CASE("UiPass: a Rectangle mask that covers its descendants draws the same bytes as no mask")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 32, 32);
			PublishMaskAssets(setup.Assets());
			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.Meshes.clear();
			snapshot.Ui.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Image, .Min = glm::vec2(6.0f), .Max = glm::vec2(14.0f), .Sheet = MaskSheet, .Frame = 0 });
			const Image unmasked = setup.Render(snapshot);
			const glm::vec2 axisX(0.98480775f, 0.17364818f);
			const glm::vec2 axisY(-0.17364818f, 0.98480775f);
			const UiTransform turn{ .X = axisX, .Y = axisY, .Offset = glm::vec2(10.0f) - (axisX * 10.0f + axisY * 10.0f) };
			snapshot.Ui.Masks.push_back(
				UiDrawMask{ .Element = UUID(1), .Shape = UiDrawMaskShape::Rectangle, .Min = glm::vec2(-6.0f), .Max = glm::vec2(26.0f), .Transform = turn });
			snapshot.Ui.Items.back().Mask = 0;
			snapshot.FrameIndex += 1;
			const Image masked = setup.Render(snapshot);
			CHECK(masked.Pixels == unmasked.Pixels);
		}

		// Through extraction: the element "Shape" over [8, 24) x [8, 24) holds a UiImage of the alpha sheet's frame (opaque red on
		// its left half, clear on its right) and an Image UiMask; its child "Fill", white over the Shape's top half, takes the
		// frame's alpha: white on the left, nothing on the right. With ShowGraphic the red frame draws below on the left half;
		// with ShowGraphic false it does not, and the bottom-left keeps the clear.
		TEST_CASE("UiPass: an Image mask takes its image's alpha, and ShowGraphic false hides the image")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 32, 32);
			PublishMaskAssets(setup.Assets());
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hud = scene.CreateEntity("Hud");
			hud.AddComponent<UiCanvasComponent>(UiCanvasComponent{});
			Entity shape = scene.CreateEntity("Shape", hud);
			shape.AddComponent<UiRectComponent>(MakeMaskRect(glm::vec2(8.0f), glm::vec2(16.0f)));
			shape.AddComponent<UiImageComponent>(UiImageComponent{ .Sheet = TypedAssetHandle<AssetType::SpriteSheet>(AlphaSheet) });
			shape.AddComponent<UiMaskComponent>(UiMaskComponent{ .Shape = UiMaskShape::Image });
			Entity fill = scene.CreateEntity("Fill", shape);
			fill.AddComponent<UiRectComponent>(MakeMaskRect(glm::vec2(0.0f), glm::vec2(16.0f, 8.0f)));
			fill.AddComponent<UiImageComponent>(UiImageComponent{});
			const auto render = [&setup, &scene](uint64_t frame)
			{
				RenderSnapshot snapshot = setup.Snapshot();
				snapshot.Meshes.clear();
				snapshot.FrameIndex = frame;
				AppendUiDrawItems(scene, ComputeUiLayout(scene, glm::uvec2(32)), snapshot.Ui);
				return setup.Render(snapshot);
			};
			const Image shown = render(1);
			shape.GetComponent<UiMaskComponent>().ShowGraphic = false;
			const Image hidden = render(2);
			const glm::ivec3 background = GetMaskPixel(hidden, 2, 2);
			// The fill on the left of the top half, white in both; nothing on its right, where the frame's alpha is 0.
			CHECK(GetMaskPixel(shown, 10, 10) == glm::ivec3(255));
			CHECK(GetMaskPixel(hidden, 10, 10) == glm::ivec3(255));
			CHECK(GetMaskPixel(shown, 21, 10) == background);
			CHECK(GetMaskPixel(hidden, 21, 10) == background);
			// The bottom-left: the red frame with ShowGraphic, the clear without it.
			CHECK(GetMaskPixel(shown, 10, 20) == glm::ivec3(255, 0, 0));
			CHECK(GetMaskPixel(hidden, 10, 20) == background);
		}

		// Through extraction: a ClipChildren panel over [8, 24) x [8, 24) turned 45 degrees about its centre (16, 16) clips its
		// child, turned back by -45 degrees to stand over the whole view, to the diamond |x - 16| + |y - 16| <= 8 sqrt 2: the
		// diamond's middle and points inside its edges draw white, the corners of its box outside it keep the clear.
		TEST_CASE("UiPass: a turned clipping element clips its descendants to its turned rectangle")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 32, 32);
			PublishMaskAssets(setup.Assets());
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hud = scene.CreateEntity("Hud");
			hud.AddComponent<UiCanvasComponent>(UiCanvasComponent{});
			Entity panel = scene.CreateEntity("Panel", hud);
			UiRectComponent rect = MakeMaskRect(glm::vec2(8.0f), glm::vec2(16.0f));
			rect.Pivot = glm::vec2(0.5f);
			rect.Position = glm::vec2(16.0f);
			rect.ClipChildren = true;
			panel.AddComponent<UiRectComponent>(rect);
			panel.AddComponent<UiRotationComponent>(UiRotationComponent{ .Angle = 45.0f });
			Entity child = scene.CreateEntity("Child", panel);
			child.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(1.0f), .Size = glm::vec2(16.0f) });
			child.AddComponent<UiRotationComponent>(UiRotationComponent{ .Angle = -45.0f });
			child.AddComponent<UiImageComponent>(UiImageComponent{});
			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.Meshes.clear();
			const Image clear = setup.Render(snapshot);
			const UiLayoutTable table = ComputeUiLayout(scene, glm::uvec2(32));
			REQUIRE(FindUiLayoutNode(table, child.GetUUID()) != nullptr);
			REQUIRE(FindUiLayoutNode(table, child.GetUUID())->Mask == panel.GetUUID());
			AppendUiDrawItems(scene, table, snapshot.Ui);
			snapshot.FrameIndex += 1;
			const Image clipped = setup.Render(snapshot);
			for (const glm::uvec2 inside : { glm::uvec2(16, 16), glm::uvec2(16, 7), glm::uvec2(25, 16), glm::uvec2(10, 16) })
			{
				CAPTURE(inside);
				CHECK(GetMaskPixel(clipped, inside.x, inside.y) == glm::ivec3(255));
			}
			// Inside the diamond's box (its bounds, about [4.7, 27.3]), outside the diamond: its corners; and outside the box.
			for (const glm::uvec2 outside : { glm::uvec2(7, 7), glm::uvec2(24, 7), glm::uvec2(24, 24), glm::uvec2(7, 24), glm::uvec2(1, 1) })
			{
				CAPTURE(outside);
				CHECK(GetMaskPixel(clipped, outside.x, outside.y) == GetMaskPixel(clear, outside.x, outside.y));
			}
		}

		// A World canvas of 64 x 64 canvas pixels over [-2, 2] x [-2, 2] at z = -6, in the middle of the view: a red square turned
		// 45 degrees about the canvas's centre and twice its size is cut to the canvas's rectangle by the masked pipeline's clip
		// (the CPU cut is exact only unturned), and a green square over the whole canvas under an Ellipse mask draws inside the
		// inscribed circle only, over the red. The canvas's points are placed in the view by the snapshot's camera.
		TEST_CASE("UiPass: a World canvas's turned and masked items are clipped to their clip and their canvas")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 64, 64);
			PublishMaskAssets(setup.Assets());
			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.Meshes.clear();
			const Image clear = setup.Render(snapshot);
			const glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -6.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.0625f, -0.0625f, 1.0f))
				* glm::translate(glm::mat4(1.0f), glm::vec3(-32.0f, -32.0f, 0.0f));
			snapshot.Ui.WorldCanvases.push_back(UiWorldCanvas{ .Canvas = UUID(0xB0A2D), .Size = glm::uvec2(64), .World = world });
			// 45 degrees about (32, 32): X = (c, c), Y = (-c, c), Offset = (32, 32) - (X 32 + Y 32) = (32, 32 - 64 c).
			const float c = 0.70710678f;
			UiDrawItem turned{ .Kind = UiDrawKind::Image, .Min = glm::vec2(-32.0f), .Max = glm::vec2(96.0f), .Color = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f) };
			turned.WorldCanvas = 0;
			turned.Transform = UiTransform{ .X = glm::vec2(c, c), .Y = glm::vec2(-c, c), .Offset = glm::vec2(32.0f, 32.0f - 64.0f * c) };
			snapshot.Ui.Items.push_back(turned);
			snapshot.Ui.Masks.push_back(UiDrawMask{ .Element = UUID(1), .Shape = UiDrawMaskShape::Ellipse, .Max = glm::vec2(64.0f) });
			UiDrawItem round{ .Kind = UiDrawKind::Image, .Max = glm::vec2(64.0f), .Color = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f), .Mask = 0 };
			round.WorldCanvas = 0;
			snapshot.Ui.Items.push_back(round);
			// A solid text in the canvas's top-left corner under the same mask (the depth-tested masked text pipeline): its glyph
			// block, x 0 to 16 and y about 3 to 26 canvas pixels, crosses the circle's edge.
			UiDrawItem letter{ .Kind = UiDrawKind::Text,
				.Max = glm::vec2(64.0f),
				.Color = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f),
				.Text = "A",
				.Font = SolidFont,
				.FontSize = 32.0f,
				.Wrap = false,
				.Mask = 0 };
			letter.WorldCanvas = 0;
			snapshot.Ui.Items.push_back(letter);
			snapshot.FrameIndex += 1;
			const Image image = setup.Render(snapshot);
			// A canvas pixel's place in the view's pixels.
			const glm::mat4 toClip = snapshot.Camera.Projection * snapshot.Camera.View * world;
			const auto place = [&toClip](glm::vec2 canvas)
			{
				const glm::vec4 clip = toClip * glm::vec4(canvas, 0.0f, 1.0f);
				return glm::uvec2(glm::vec2((clip.x / clip.w + 1.0f) * 32.0f, (1.0f - clip.y / clip.w) * 32.0f));
			};
			CHECK(GetMaskPixel(image, place(glm::vec2(32.0f)).x, place(glm::vec2(32.0f)).y) == glm::ivec3(0, 255, 0));
			CHECK(GetMaskPixel(image, place(glm::vec2(4.0f)).x, place(glm::vec2(4.0f)).y) == glm::ivec3(255, 0, 0));
			// The text inside the circle draws over the round image; outside it, in its glyph block, the turned square shows.
			CHECK(GetMaskPixel(image, place(glm::vec2(12.0f, 20.0f)).x, place(glm::vec2(12.0f, 20.0f)).y) == glm::ivec3(0, 0, 255));
			CHECK(GetMaskPixel(image, place(glm::vec2(4.0f, 6.0f)).x, place(glm::vec2(4.0f, 6.0f)).y) == glm::ivec3(255, 0, 0));
			// Outside the canvas, inside the turned square (which reaches about 58 canvas pixels past each edge's middle).
			for (const glm::vec2 outside : { glm::vec2(-12.0f, 32.0f), glm::vec2(76.0f, 32.0f), glm::vec2(32.0f, -12.0f), glm::vec2(32.0f, 76.0f) })
			{
				CAPTURE(outside);
				const glm::uvec2 pixel = place(outside);
				CHECK(GetMaskPixel(image, pixel.x, pixel.y) == GetMaskPixel(clear, pixel.x, pixel.y));
			}
		}

		// The view's mask buffer grows to the frame's need (ADR 0078's W58.2 record): 24 squares of 4 x 4 pixels, each under an
		// Ellipse mask of its own, take 48 slots, past the buffer's first 16; every square draws its middle.
		TEST_CASE("UiPass: a frame with more masked runs than the mask buffer's first capacity draws them all")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 32, 32);
			PublishMaskAssets(setup.Assets());
			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.Meshes.clear();
			for (uint32_t index = 0; index < 24; ++index)
			{
				const glm::vec2 min(static_cast<float>(4 * (index % 8)), static_cast<float>(4 * (index / 8)));
				snapshot.Ui.Masks.push_back(UiDrawMask{ .Element = UUID(100 + index), .Shape = UiDrawMaskShape::Ellipse, .Min = min, .Max = min + 4.0f });
				snapshot.Ui.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Image, .Min = min, .Max = min + 4.0f, .Mask = index });
			}
			REQUIRE(CountUiMaskRecords(snapshot.Ui) == 48);
			const Image image = setup.Render(snapshot);
			for (uint32_t index = 0; index < 24; ++index)
			{
				CAPTURE(index);
				CHECK(GetMaskPixel(image, 4 * (index % 8) + 1, 4 * (index / 8) + 1) == glm::ivec3(255));
				CHECK(GetMaskPixel(image, 4 * (index % 8) + 2, 4 * (index / 8) + 2) == glm::ivec3(255));
			}
			// The same frame again draws the same image (the buffer kept at its size).
			snapshot.FrameIndex += 1;
			CHECK(setup.Render(snapshot).Pixels == image.Pixels);
		}

		// The Prepare stage sizes the mask buffer (CountUiMaskRecords); a creation that failed (out of memory, or past its most
		// records) leaves it missing or too small, an expected failure the stage reports. RecordUiPass then draws a masked run
		// without a slot as nothing, and the runs before it and every unmasked run as before, without an error: with no buffer
		// the plain left half draws and the masked right half does not; with one slot the first of two masked halves draws and
		// the second does not; with two both draw.
		TEST_CASE("UiPass: a masked run without a slot in the mask buffer draws nothing, and the other runs draw")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			Test::InMemoryAssetManager assets;
			GpuResourceCache cache(device, assets);
			Result<Scope<QuadBatcher>> quads = QuadBatcher::Create(device, gpu.GetPipelines());
			REQUIRE_MESSAGE(quads.has_value(), quads.error().ToString());
			Result<Scope<TextRenderer>> text = TextRenderer::Create(device, gpu.GetPipelines());
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			nvrhi::TextureDesc colorDesc;
			colorDesc.width = 32;
			colorDesc.height = 32;
			colorDesc.format = LdrColorFormat;
			colorDesc.isRenderTarget = true;
			colorDesc.isShaderResource = true;
			colorDesc.initialState = nvrhi::ResourceStates::RenderTarget;
			colorDesc.keepInitialState = true;
			colorDesc.debugName = "UiPassMaskTests.LdrColor";
			nvrhi::TextureDesc depthDesc = colorDesc;
			depthDesc.format = SceneDepthFormat;
			depthDesc.initialState = nvrhi::ResourceStates::DepthWrite;
			depthDesc.debugName = "UiPassMaskTests.SceneDepth";
			Result<nvrhi::TextureHandle> color = device.CreateTexture(colorDesc);
			Result<nvrhi::TextureHandle> depth = device.CreateTexture(depthDesc);
			REQUIRE(color.has_value());
			REQUIRE(depth.has_value());
			Result<nvrhi::FramebufferHandle> framebuffer = device.CreateFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(*color).setDepthAttachment(*depth));
			REQUIRE(framebuffer.has_value());
			nvrhi::BufferDesc bufferDesc;
			bufferDesc.byteSize = sizeof(ViewConstants);
			bufferDesc.isConstantBuffer = true;
			bufferDesc.initialState = nvrhi::ResourceStates::ConstantBuffer;
			bufferDesc.keepInitialState = true;
			bufferDesc.debugName = "UiPassMaskTests.ViewConstants";
			Result<nvrhi::BufferHandle> view = device.CreateBuffer(bufferDesc);
			REQUIRE(view.has_value());
			bufferDesc.byteSize = 2 * UiMaskConstantsStride;
			bufferDesc.debugName = "UiPassMaskTests.UiMaskConstants";
			Result<nvrhi::BufferHandle> maskBuffer = device.CreateBuffer(bufferDesc);
			REQUIRE(maskBuffer.has_value());
			const auto record = [&](const UiDrawList& list, nvrhi::IBuffer* masks, uint32_t capacity) -> Image
			{
				const UiPassPlan plan = PlanUiPass(list, assets);
				Result<nvrhi::CommandListHandle> commandList = device.CreateCommandList();
				REQUIRE(commandList.has_value());
				(*commandList)->open();
				(*commandList)->clearTextureFloat(*color, nvrhi::AllSubresources, nvrhi::Color(0.0f));
				(*commandList)->clearDepthStencilTexture(*depth, nvrhi::AllSubresources, true, 0.0f, false, 0);
				PassBindingCache quadBindings;
				PassBindingCache textBindings;
				RenderPassCounters counters;
				const UiPassInputs inputs{ .Plan = &plan,
					.Quads = quads->get(),
					.Text = text->get(),
					.Resources = &cache,
					.Assets = &assets,
					.Framebuffer = *framebuffer,
					.ViewConstants = *view,
					.MaskConstants = masks,
					.MaskCapacity = capacity };
				const Result<uint32_t> recorded = RecordUiPass(**commandList, quadBindings, textBindings, inputs, counters);
				(*commandList)->close();
				device.ExecuteCommandList(**commandList);
				REQUIRE_MESSAGE(recorded.has_value(), recorded.error().ToString());
				CHECK(*recorded == plan.DrawnItems);
				Readback readback(device);
				Result<Image> image = readback.ReadTexture(**color);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				return std::move(*image);
			};

			// No buffer: the plain half draws, the masked half does not.
			UiDrawList list;
			list.Masks.push_back(UiDrawMask{ .Element = UUID(1), .Shape = UiDrawMaskShape::Rectangle, .Min = glm::vec2(16.0f, 0.0f), .Max = glm::vec2(32.0f) });
			list.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Image, .Min = glm::vec2(0.0f), .Max = glm::vec2(16.0f, 32.0f) });
			list.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Image, .Min = glm::vec2(16.0f, 0.0f), .Max = glm::vec2(32.0f), .Mask = 0 });
			const Image missing = record(list, nullptr, 0);
			CHECK(GetMaskPixel(missing, 8, 8) == glm::ivec3(255));
			CHECK(GetMaskPixel(missing, 24, 8) == glm::ivec3(0));

			// Two masked halves, each its own mask: one slot draws the first, two draw both.
			list.Masks.insert(list.Masks.begin(), UiDrawMask{ .Element = UUID(2), .Shape = UiDrawMaskShape::Rectangle, .Max = glm::vec2(16.0f, 32.0f) });
			list.Items[0].Mask = 0;
			list.Items[1].Mask = 1;
			REQUIRE(CountUiMaskRecords(list) == 4);
			const Image one = record(list, *maskBuffer, 1);
			CHECK(GetMaskPixel(one, 8, 8) == glm::ivec3(255));
			CHECK(GetMaskPixel(one, 24, 8) == glm::ivec3(0));
			const Image two = record(list, *maskBuffer, 2);
			CHECK(GetMaskPixel(two, 8, 8) == glm::ivec3(255));
			CHECK(GetMaskPixel(two, 24, 8) == glm::ivec3(255));
			device.WaitForIdle();
		}

		// The recreation protocol (C18.3; §8.14 item 10): the masked pipelines are the QuadBatcher's and the TextRenderer's
		// (SceneRendererPipelines') and the mask buffer is SceneRenderer's state, so their owners' recovery recreates them: a
		// turned image, an image and a text under an Ellipse mask draw the same image before and after a loss.
		TEST_CASE("UiPass: a device loss recreates the masked pipelines and a turned, masked UI draws the same image afterwards")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu, 32, 32);
			PublishMaskAssets(setup.Assets());
			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.Meshes.clear();
			UiDrawItem turned{ .Kind = UiDrawKind::Image, .Min = glm::vec2(6.0f), .Max = glm::vec2(14.0f), .Sheet = MaskSheet, .Frame = 0 };
			turned.Transform = MakeQuarterTurnAbout(glm::vec2(10.0f));
			snapshot.Ui.Items.push_back(turned);
			snapshot.Ui.Masks.push_back(UiDrawMask{ .Element = UUID(1), .Shape = UiDrawMaskShape::Ellipse, .Min = glm::vec2(16.0f), .Max = glm::vec2(32.0f) });
			snapshot.Ui.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Image, .Min = glm::vec2(16.0f), .Max = glm::vec2(32.0f), .Mask = 0 });
			snapshot.Ui.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Text,
				.Min = glm::vec2(16.0f),
				.Max = glm::vec2(32.0f),
				.Color = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f),
				.Text = "AB",
				.Font = SolidFont,
				.FontSize = 10.0f,
				.Mask = 0 });
			Test::DeviceLossTest test;
			test.Owners = { "SceneRendererPipelines", "SceneRenderer" };
			test.Use = [&gpu, &setup, &snapshot]() -> Result<std::vector<std::byte>>
			{
				ENGINE_TRY_ASSIGN(nvrhi::CommandListHandle list, gpu.GetDevice().CreateCommandList());
				list->open();
				const Status rendered = setup.Renderer().Render(*list, snapshot);
				list->close();
				setup.Renderer().OnSubmitted(snapshot.FrameIndex, gpu.GetDevice().ExecuteCommandList(*list));
				++snapshot.FrameIndex;
				ENGINE_TRY(rendered);
				nvrhi::ITexture* image = setup.Renderer().GetFinalTexture();
				if (image == nullptr)
					return MakeError(ErrorCode::InvalidState, "the renderer has no final texture");
				Readback readback(gpu.GetDevice());
				ENGINE_TRY_ASSIGN(const Image pixels, readback.ReadTexture(*image));
				return pixels.Pixels;
			};
			const Result<Test::DeviceLossReport> report = Test::RunDeviceLossTest(gpu, test);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			REQUIRE(report->Before.size() >= 4);
			CHECK(report->After == report->Before);
		}
	}

}
