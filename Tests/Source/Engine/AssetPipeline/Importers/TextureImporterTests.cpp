#include "TestsPCH.h"

#include "Engine/AssetPipeline/Importers/TextureImporter.h"

#include "Engine/Asset/TextureCompression.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Hash.h"
#include "Engine/Graphics/Image.h"
#include "Support/AssetTestFixture.h"
#include "Support/Fuzz.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace Engine {

	namespace {

		// Imports `relative` through the importer with a .meta's settings: `usage`, mips, and `compression` when given (an
		// earlier .meta, without the member, when not).
		Result<ImportResult> ImportTexture(Test::AssetTestFixture& fixture, std::string_view relative, std::string_view usage,
			std::optional<std::string_view> compression = std::nullopt)
		{
			const VfsPath source = fixture.ProjectPath(relative);
			const Buffer bytes = fixture.ReadProjectFile(relative);
			Json settings = Json::object();
			settings["Usage"] = std::string(usage);
			settings["GenerateMips"] = true;
			if (compression.has_value())
				settings["Compression"] = std::string(*compression);
			AssetMetadata metadata;
			metadata.Handle = AssetHandle(0x7e57000000000001ull);
			metadata.Type = AssetType::Texture;
			metadata.Importer = std::string(TextureImporter::Id);
			metadata.ImporterVersion = TextureImporter::Version;
			metadata.Settings = VariantValue(settings);
			ImportContext context({
				.Vfs = &fixture.GetVfs(),
				.SourcePath = source,
				.SourceBytes = bytes,
				.Settings = VariantValue(settings),
				.Registry = &fixture.GetRegistry(),
				.Assets = {},
				.EnvironmentBaker = nullptr,
				.ScriptDiagnostics = nullptr,
			});
			return TextureImporter().Import(context, metadata);
		}

		AssetRef<TextureData> LoadMainTexture(const ImportResult& result)
		{
			REQUIRE(result.Artifacts.size() == 1);
			Result<AssetRef<TextureData>> texture = LoadCookedTexture(result.Artifacts.front().Cooked);
			REQUIRE_MESSAGE(texture.has_value(), texture.error().ToString());
			return std::move(*texture);
		}

		// A committed fixture of Tests/Data/Assets/Textures (written by Tests/Data/Generate/MakeTextureFixtures.py).
		Buffer ReadTextureFixture(std::string_view name)
		{
			Result<Buffer> bytes = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Textures") / std::string(name));
			REQUIRE_MESSAGE(bytes.has_value(), bytes.error().ToString());
			return std::move(*bytes);
		}

		// Imports encoded bytes and loads the cooked texture back.
		AssetRef<TextureData> ImportFromMemory(std::span<const std::byte> encoded, TextureImportSettings settings, std::string_view name)
		{
			Result<Buffer> cooked = TextureImporter::ImportTextureFromMemory(encoded, settings, name);
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			Result<AssetRef<TextureData>> texture = LoadCookedTexture(*cooked);
			REQUIRE_MESSAGE(texture.has_value(), texture.error().ToString());
			return std::move(*texture);
		}

		// The RGBA texel (x, y) of mip level `level`.
		std::array<uint8_t, 4> GetTexel(const TextureData& texture, uint32_t level, uint32_t x, uint32_t y)
		{
			const std::span<const std::byte> pixels = GetMipPixels(texture, level);
			const size_t offset = (static_cast<size_t>(y) * texture.Mips[level].Width + x) * 4;
			return { std::to_integer<uint8_t>(pixels[offset]), std::to_integer<uint8_t>(pixels[offset + 1]), std::to_integer<uint8_t>(pixels[offset + 2]),
				std::to_integer<uint8_t>(pixels[offset + 3]) };
		}

		// A two-texel PNG: opaque black, then opaque white.
		Buffer MakeBlackWhitePng()
		{
			Result<Image> image = CreateImage(2, 1, nvrhi::Format::RGBA8_UNORM);
			REQUIRE(image.has_value());
			for (size_t channel = 0; channel < 4; ++channel)
			{
				image->Pixels[channel] = std::byte{ channel == 3 ? uint8_t{ 255 } : uint8_t{ 0 } };
				image->Pixels[4 + channel] = std::byte{ 255 };
			}
			Result<Buffer> png = EncodePng(*image);
			REQUIRE(png.has_value());
			return std::move(*png);
		}

		constexpr TextureImportSettings ColorSettings{ .Usage = TextureUsage::Color, .GenerateMips = true };
		// The settings of the cases that check decoded texels and mips: version 1's RGBA8 levels (Compression None,
		// Docs/Decisions/0034-m23-contract.md decision 13).
		constexpr TextureImportSettings UncompressedColor{ .Usage = TextureUsage::Color, .GenerateMips = true, .Compression = TextureCompression::None };
		constexpr TextureImportSettings UncompressedLinear{ .Usage = TextureUsage::Linear, .GenerateMips = true, .Compression = TextureCompression::None };

	}

	TEST_SUITE("AssetPipeline")
	{
		TEST_CASE("TextureImporter: 200 seeded mutations of PNG, JPEG, TGA and BMP files never crash" * doctest::test_suite(Test::FuzzSuite))
		{
			// The seed corpus: the texture fixtures of Tests/Data/Assets (stb_image's four formats, the truncated PNG included),
			// imported from memory with a random usage and mip choice. A texture the importer accepts loads as a valid cooked
			// texture.
			const std::filesystem::path assets = Test::GetTestDataPath("Assets");
			std::vector<Buffer> seeds;
			for (const std::string_view extension : { ".png", ".jpg", ".jpeg", ".tga", ".bmp" })
			{
				for (Buffer& seed : Test::ReadFuzzSeeds(assets, extension))
					seeds.push_back(std::move(seed));
			}
			const Test::FuzzRun run = Test::RunFuzzCase(0x7E571, 200, [&seeds](Random& random, uint64_t /*index*/)
			{
				Buffer mutated = seeds[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(seeds.size()) - 1))];
				Test::MutateBytes(mutated, random);
				static constexpr std::array<TextureUsage, 3> Usages = { TextureUsage::Color, TextureUsage::Linear, TextureUsage::NormalMap };
				const TextureImportSettings settings{ .Usage = Usages[static_cast<size_t>(random.RangeInt(0, 2))],
					.GenerateMips = random.NextBool(),
					.Compression = random.NextBool() ? TextureCompression::Auto : TextureCompression::None };
				const Result<Buffer> cooked = TextureImporter::ImportTextureFromMemory(mutated, settings, "Fuzz.png");
				if (!cooked.has_value())
				{
					CHECK(cooked.error().GetCode() == ErrorCode::ImportFailed);
					return false;
				}
				const Result<AssetRef<TextureData>> texture = LoadCookedTexture(*cooked);
				REQUIRE_MESSAGE(texture.has_value(), texture.error().ToString());
				CHECK(ValidateTextureData(**texture).has_value());
				return true;
			});
			if (Test::IsFuzzSample(run.Range))
			{
				CHECK(run.Counts.Rejected > 0);
				CHECK(run.Counts.Accepted > 0);
			}
		}

		// M23 (C23.1, R-TEXC-BC; Docs/Decisions/0034-m23-contract.md decision 13, stream X): TextureImporter version 2's
		// Compression Auto cooks a Color texture as BC7 sRGB, every Linear texture as BC7 and a NormalMap as BC5, every level
		// BC blocks; None cooks version 1's RGBA8 levels. A grey Linear texture is BC7 too, never BC4, whose texels sample as
		// (r, 0, 0, 1): as a metallic-roughness map (G roughness, B metallic) it must decode with G and B equal to R, as its
		// None import samples.
		TEST_CASE("TextureImporter: Compression Auto cooks BC7 and BC5 by usage, and None keeps RGBA8")
		{
			constexpr auto BC5Unorm = TextureFormat::BC5Unorm;
			constexpr auto BC7Unorm = TextureFormat::BC7Unorm;
			constexpr auto BC7Srgb = TextureFormat::BC7Srgb;
			CHECK(TextureImporter::Version == 2);
			CHECK(TextureData::FormatVersion == 2);
			const Buffer rgba = ReadTextureFixture("Rgba.png");
			const Buffer grey = ReadTextureFixture("Grey.png");
			const Buffer normal = ReadTextureFixture("Normal.png");
			CHECK(ImportFromMemory(rgba, ColorSettings, "Rgba.png")->Format == BC7Srgb);
			CHECK(ImportFromMemory(rgba, { .Usage = TextureUsage::Linear, .GenerateMips = true }, "Rgba.png")->Format == BC7Unorm);
			const AssetRef<TextureData> greyData = ImportFromMemory(grey, { .Usage = TextureUsage::Linear, .GenerateMips = true }, "Grey.png");
			REQUIRE(greyData->Format == BC7Unorm);
			const TextureMip& greyLevel = greyData->Mips.front();
			const Result<Buffer> greyTexels = DecompressTextureBlocks(TextureBlockCodec::BC7, greyLevel.Width, greyLevel.Height, GetMipPixels(*greyData, 0));
			REQUIRE_MESSAGE(greyTexels.has_value(), greyTexels.error().ToString());
			for (size_t texel = 0; texel < greyTexels->size(); texel += 4)
			{
				const int red = std::to_integer<int>((*greyTexels)[texel]);
				CHECK(std::abs(std::to_integer<int>((*greyTexels)[texel + 1]) - red) <= 2);
				CHECK(std::abs(std::to_integer<int>((*greyTexels)[texel + 2]) - red) <= 2);
			}
			const AssetRef<TextureData> normalMap = ImportFromMemory(normal, { .Usage = TextureUsage::NormalMap, .GenerateMips = true }, "Normal.png");
			CHECK(normalMap->Format == BC5Unorm);
			// Normal.png is 8 x 8: its levels are 2 x 2, 1 x 1, 1 x 1 and 1 x 1 blocks of 16 bytes.
			REQUIRE(normalMap->Mips.size() == 4);
			CHECK(normalMap->Mips[0].Size == 64);
			CHECK(normalMap->Mips[3].Size == 16);
			CHECK(ImportFromMemory(rgba, { .Usage = TextureUsage::Color, .GenerateMips = true, .Compression = TextureCompression::None }, "Rgba.png")
					  ->Format
				== TextureFormat::RGBA8Srgb);

			// Every Auto level holds the blocks of its None level's texels: the levels are made in RGBA8 whatever the setting.
			const AssetRef<TextureData> compressed = ImportFromMemory(rgba, ColorSettings, "Rgba.png");
			const AssetRef<TextureData> uncompressed = ImportFromMemory(rgba, UncompressedColor, "Rgba.png");
			REQUIRE(compressed->Mips.size() == uncompressed->Mips.size());
			for (uint32_t level = 0; level < compressed->Mips.size(); ++level)
			{
				CAPTURE(level);
				const TextureMip& mip = uncompressed->Mips[level];
				CHECK(compressed->Mips[level].Width == mip.Width);
				CHECK(compressed->Mips[level].Height == mip.Height);
				const Result<Buffer> blocks = CompressTextureBlocks(TextureBlockCodec::BC7, mip.Width, mip.Height, GetMipPixels(*uncompressed, level));
				REQUIRE_MESSAGE(blocks.has_value(), blocks.error().ToString());
				CHECK(std::ranges::equal(GetMipPixels(*compressed, level), *blocks));
			}
		}

		// M23 acceptance (Docs/Decisions/0034-m23-contract.md decision 13): cooked BC bytes are byte-identical from the Debug
		// and Release editors of one compiler. Every committed texture fixture (PNG, JPEG, TGA and BMP) cooks with Compression
		// Auto in every usage, mips included, to artifacts whose XXH64 is the committed digest, in Debug and in Release (never
		// compared across compilers, plan §7 item 12). A different digest in one configuration is a determinism failure; a
		// deliberate change to the cooked bytes (the codec's settings, the mips, the payload) updates it with the importer's
		// version, and a fixture added to the set updates it too (M58's MaskShape.png, at phase 10's landing; M59's DecalTrack.png
		// and DecalTrackNormal.png: the same digest in Debug and Release).
		TEST_CASE("TextureImporter: the fixture set cooks to the committed BC bytes in every configuration")
		{
			Result<std::vector<std::string>> fixtures = Test::ListTestDataFiles("Assets/Textures", { ".png", ".jpg", ".jpeg", ".bmp", ".tga" });
			REQUIRE(fixtures.has_value());
			XXH64Hasher hasher;
			size_t artifacts = 0;
			for (const std::string& path : *fixtures)
			{
				if (path.ends_with("Truncated.png"))
					continue;
				CAPTURE(path);
				Result<Buffer> encoded = FileSystem::ReadFile(Test::GetTestDataPath(path));
				REQUIRE(encoded.has_value());
				for (const TextureUsage usage : { TextureUsage::Color, TextureUsage::Linear, TextureUsage::NormalMap })
				{
					const Result<Buffer> cooked = TextureImporter::ImportTextureFromMemory(*encoded, { .Usage = usage, .GenerateMips = true }, path);
					REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
					hasher.Update(*cooked);
					++artifacts;
				}
			}
			CHECK(artifacts == 3 * (fixtures->size() - 1));
			CHECK_MESSAGE(hasher.Digest() == 0x36885D435A609639ULL, std::format("digest {:016x}", hasher.Digest()));
		}

		TEST_CASE("TextureImporter: a PNG imports with a full sRGB mip chain")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Wood.png", Test::MakeTestPng(16, 8, 5));
			Result<ImportResult> imported = ImportTexture(fixture, "Assets/Wood.png", "Color", "None");
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			CHECK(imported->Artifacts.front().Handle == AssetHandle(0x7e57000000000001ull));
			CHECK(imported->Artifacts.front().SubAssetKey.empty());
			CHECK(imported->Artifacts.front().Type == AssetType::Texture);
			CHECK(imported->Dependencies.empty());
			CHECK(imported->Diagnostics.empty());
			const AssetRef<TextureData> texture = LoadMainTexture(*imported);
			CHECK(texture->Format == TextureFormat::RGBA8Srgb);
			CHECK(texture->Width == 16);
			CHECK(texture->Height == 8);
			CHECK(texture->Mips.size() == 5);
			// Mip 0 holds the decoded texels unchanged.
			Result<Image> decoded = DecodePng(fixture.ReadProjectFile("Assets/Wood.png"));
			REQUIRE(decoded.has_value());
			CHECK(std::ranges::equal(GetMipPixels(*texture, 0), decoded->Pixels));
		}

		TEST_CASE("TextureImporter: normal maps are linear and renormalized per mip")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Normal.png", Test::MakeTestPng(8, 8, 9));
			Result<ImportResult> imported = ImportTexture(fixture, "Assets/Normal.png", "NormalMap", "None");
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<TextureData> texture = LoadMainTexture(*imported);
			CHECK(texture->Format == TextureFormat::RGBA8Unorm);
			for (uint32_t level = 1; level < texture->Mips.size(); ++level)
			{
				const std::span<const std::byte> pixels = GetMipPixels(*texture, level);
				for (size_t offset = 0; offset < pixels.size(); offset += 4)
				{
					const auto decode = [&pixels](size_t index)
					{
						return static_cast<float>(std::to_integer<uint8_t>(pixels[index])) / 127.5f - 1.0f;
					};
					const float length = std::sqrt(decode(offset) * decode(offset) + decode(offset + 1) * decode(offset + 1)
						+ decode(offset + 2) * decode(offset + 2));
					CHECK(length == doctest::Approx(1.0f).epsilon(0.02));
				}
			}
		}

		TEST_CASE("TextureImporter: corrupt and oversized images fail with ImportFailed")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectText("Assets/Broken.png", "not a png");
			Result<ImportResult> broken = ImportTexture(fixture, "Assets/Broken.png", "Color");
			REQUIRE_FALSE(broken.has_value());
			CHECK(broken.error().GetCode() == ErrorCode::ImportFailed);

			fixture.WriteProjectFile("Assets/Wide.png", Test::MakeTestPng(MaxTextureDimension + 1, 1));
			Result<ImportResult> wide = ImportTexture(fixture, "Assets/Wide.png", "Color");
			REQUIRE_FALSE(wide.has_value());
			CHECK(wide.error().GetCode() == ErrorCode::ImportFailed);
			CHECK(wide.error().ToString().find("16384") != std::string::npos);

			const Result<Buffer> truncated = TextureImporter::ImportTextureFromMemory(ReadTextureFixture("Truncated.png"), ColorSettings, "Truncated.png");
			REQUIRE_FALSE(truncated.has_value());
			CHECK(truncated.error().GetCode() == ErrorCode::ImportFailed);
			const Result<Buffer> empty = TextureImporter::ImportTextureFromMemory({}, ColorSettings, "Empty.png");
			REQUIRE_FALSE(empty.has_value());
			CHECK(empty.error().GetCode() == ErrorCode::ImportFailed);
		}

		TEST_CASE("TextureImporter: GIF, HDR and other formats stb_image could decode are refused")
		{
			for (const std::string_view signature : { std::string_view("GIF89a\x01\x00\x01\x00", 10), std::string_view("#?RADIANCE\n"), std::string_view("P6\n1 1\n255\n") })
			{
				CAPTURE(std::string(signature.substr(0, 2)));
				const Result<Buffer> refused = TextureImporter::ImportTextureFromMemory(AsBytes(signature), ColorSettings, "Renamed.png");
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::ImportFailed);
				CHECK(refused.error().ToString().find("Renamed.png") != std::string::npos);
			}
		}

		TEST_CASE("TextureImporter: ImportTextureFromMemory matches Import")
		{
			Test::AssetTestFixture fixture;
			const Buffer png = Test::MakeTestPng(4, 4, 2);
			fixture.WriteProjectFile("Assets/Small.png", png);
			Result<ImportResult> imported = ImportTexture(fixture, "Assets/Small.png", "Linear");
			REQUIRE(imported.has_value());
			Result<Buffer> direct = TextureImporter::ImportTextureFromMemory(png, { .Usage = TextureUsage::Linear, .GenerateMips = true }, "Small.png");
			REQUIRE(direct.has_value());
			CHECK(*direct == imported->Artifacts.front().Cooked);
		}

		TEST_CASE("TextureImporter: Color mips are filtered in linear light, Linear mips on the stored values")
		{
			const Buffer png = MakeBlackWhitePng();
			const AssetRef<TextureData> color = ImportFromMemory(png, UncompressedColor, "BlackWhite.png");
			REQUIRE(color->Mips.size() == 2);
			// The mean of black and white is 0.5 in linear light: 188 in sRGB.
			const std::array<uint8_t, 4> srgb = GetTexel(*color, 1, 0, 0);
			CHECK(srgb[0] >= 186);
			CHECK(srgb[0] <= 189);
			CHECK(srgb[3] == 255);

			const AssetRef<TextureData> linear = ImportFromMemory(png, UncompressedLinear, "BlackWhite.png");
			CHECK(linear->Format == TextureFormat::RGBA8Unorm);
			const std::array<uint8_t, 4> stored = GetTexel(*linear, 1, 0, 0);
			CHECK(stored[0] >= 127);
			CHECK(stored[0] <= 128);
		}

		TEST_CASE("TextureImporter: without GenerateMips only the base level is cooked")
		{
			const AssetRef<TextureData> texture = ImportFromMemory(Test::MakeTestPng(8, 4, 1),
				{ .Usage = TextureUsage::Color, .GenerateMips = false, .Compression = TextureCompression::None }, "Flat.png");
			CHECK(texture->Mips.size() == 1);
			CHECK(texture->Pixels.size() == 8 * 4 * 4);
			// Compressed, the base level alone holds its 2 x 1 BC7 blocks.
			const AssetRef<TextureData> compressed = ImportFromMemory(Test::MakeTestPng(8, 4, 1), { .Usage = TextureUsage::Color, .GenerateMips = false }, "Flat.png");
			CHECK(compressed->Mips.size() == 1);
			CHECK(compressed->Pixels.size() == 2 * 16);
		}

		TEST_CASE("TextureImporter: odd sizes round every mip level down to 1x1")
		{
			const AssetRef<TextureData> texture = ImportFromMemory(ReadTextureFixture("Rgb.png"), UncompressedColor, "Rgb.png");
			REQUIRE(texture->Mips.size() == 3);
			CHECK(texture->Mips[1].Width == 3);
			CHECK(texture->Mips[1].Height == 2);
			CHECK(texture->Mips[2].Width == 1);
			CHECK(texture->Mips[2].Height == 1);
			CHECK(GetTexel(*texture, 0, 1, 1) == std::array<uint8_t, 4>{ 48, 82, 18, 255 });
		}

		TEST_CASE("TextureImporter: PNG, BMP and TGA variants decode to the expected RGBA texels")
		{
			const TextureImportSettings flat{ .Usage = TextureUsage::Linear, .GenerateMips = false, .Compression = TextureCompression::None };

			const AssetRef<TextureData> grey = ImportFromMemory(ReadTextureFixture("Grey.png"), flat, "Grey.png");
			CHECK(GetTexel(*grey, 0, 1, 2) == std::array<uint8_t, 4>{ 153, 153, 153, 255 });

			const AssetRef<TextureData> greyAlpha = ImportFromMemory(ReadTextureFixture("GreyAlpha.png"), flat, "GreyAlpha.png");
			CHECK(GetTexel(*greyAlpha, 0, 2, 1) == std::array<uint8_t, 4>{ 120, 120, 120, 155 });

			// Palette entries red, green, blue, yellow; tRNS alpha 255, 128, 0 and the missing fourth entry opaque.
			const AssetRef<TextureData> palette = ImportFromMemory(ReadTextureFixture("Palette.png"), flat, "Palette.png");
			CHECK(GetTexel(*palette, 0, 0, 0) == std::array<uint8_t, 4>{ 255, 0, 0, 255 });
			CHECK(GetTexel(*palette, 0, 1, 0) == std::array<uint8_t, 4>{ 0, 255, 0, 128 });
			CHECK(GetTexel(*palette, 0, 1, 1) == std::array<uint8_t, 4>{ 0, 0, 255, 0 });
			CHECK(GetTexel(*palette, 0, 3, 0) == std::array<uint8_t, 4>{ 255, 255, 0, 255 });

			// 16-bit channels keep their high byte.
			const AssetRef<TextureData> deep = ImportFromMemory(ReadTextureFixture("Deep.png"), flat, "Deep.png");
			CHECK(GetTexel(*deep, 0, 0, 0) == std::array<uint8_t, 4>{ 4, 16, 255, 255 });
			CHECK(GetTexel(*deep, 0, 2, 1) == std::array<uint8_t, 4>{ 239, 212, 185, 255 });

			const AssetRef<TextureData> bmp = ImportFromMemory(ReadTextureFixture("Solid.bmp"), flat, "Solid.bmp");
			CHECK(bmp->Width == 5);
			CHECK(bmp->Height == 3);
			CHECK(GetTexel(*bmp, 0, 0, 0) == std::array<uint8_t, 4>{ 0, 0, 200, 255 });
			CHECK(GetTexel(*bmp, 0, 4, 2) == std::array<uint8_t, 4>{ 200, 240, 40, 255 });

			// Stored bottom row first (bottom-left origin); rows come out top first.
			const AssetRef<TextureData> tga = ImportFromMemory(ReadTextureFixture("Alpha.tga"), flat, "Alpha.tga");
			CHECK(GetTexel(*tga, 0, 0, 0) == std::array<uint8_t, 4>{ 255, 0, 0, 64 });
			CHECK(GetTexel(*tga, 0, 2, 1) == std::array<uint8_t, 4>{ 95, 200, 200, 192 });

			const AssetRef<TextureData> rle = ImportFromMemory(ReadTextureFixture("Rle.tga"), flat, "Rle.tga");
			CHECK(GetTexel(*rle, 0, 2, 0) == std::array<uint8_t, 4>{ 30, 20, 10, 255 });
			CHECK(GetTexel(*rle, 0, 3, 0) == std::array<uint8_t, 4>{ 60, 50, 40, 255 });
			CHECK(GetTexel(*rle, 0, 3, 1) == std::array<uint8_t, 4>{ 180, 170, 160, 255 });
		}

		TEST_CASE("TextureImporter: baseline JPEGs decode close to their source colours")
		{
			const AssetRef<TextureData> photo = ImportFromMemory(ReadTextureFixture("Photo.jpg"), UncompressedColor, "Photo.jpg");
			CHECK(photo->Width == 16);
			CHECK(photo->Height == 16);
			CHECK(photo->Mips.size() == 5);
			// The source texel (x, y) is (15x, 15y, 255 - 7(x + y)); quality 90 keeps a smooth gradient within a few levels.
			for (const auto [x, y] : { std::pair<uint32_t, uint32_t>{ 3, 4 }, std::pair<uint32_t, uint32_t>{ 12, 9 } })
			{
				const std::array<uint8_t, 4> texel = GetTexel(*photo, 0, x, y);
				CHECK(std::abs(static_cast<int>(texel[0]) - static_cast<int>(15 * x)) <= 12);
				CHECK(std::abs(static_cast<int>(texel[1]) - static_cast<int>(15 * y)) <= 12);
				CHECK(std::abs(static_cast<int>(texel[2]) - static_cast<int>(255 - 7 * (x + y))) <= 12);
				CHECK(texel[3] == 255);
			}

			const AssetRef<TextureData> grey = ImportFromMemory(ReadTextureFixture("GreyPhoto.jpg"), UncompressedColor, "GreyPhoto.jpg");
			CHECK(grey->Width == 8);
			const std::array<uint8_t, 4> texel = GetTexel(*grey, 0, 5, 5);
			CHECK(texel[0] == texel[1]);
			CHECK(texel[1] == texel[2]);
		}

		TEST_CASE("TextureImporter: a .jpeg source imports through the importer like a .jpg")
		{
			// Baseline.jpeg (ADR 0022 decision 16, its own source format row): the left 8 x 8 block is a warm horizontal ramp
			// (200 + 3x, 64 + 12x, 32), the right one a cool vertical ramp (40, 96 + 16y, 160 + 10y).
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Textures/Baseline.jpeg", ReadTextureFixture("Baseline.jpeg"));
			Result<ImportResult> imported = ImportTexture(fixture, "Assets/Textures/Baseline.jpeg", "Color", "None");
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			CHECK(imported->Diagnostics.empty());
			const AssetRef<TextureData> texture = LoadMainTexture(*imported);
			CHECK(texture->Format == TextureFormat::RGBA8Srgb);
			CHECK(texture->Width == 16);
			CHECK(texture->Height == 8);
			CHECK(texture->Mips.size() == 5);
			const auto near = [](uint8_t actual, int expected)
			{
				return std::abs(static_cast<int>(actual) - expected) <= 12;
			};
			const std::array<uint8_t, 4> warm = GetTexel(*texture, 0, 3, 4);
			CHECK(near(warm[0], 209));
			CHECK(near(warm[1], 100));
			CHECK(near(warm[2], 32));
			CHECK(warm[3] == 255);
			const std::array<uint8_t, 4> cool = GetTexel(*texture, 0, 12, 2);
			CHECK(near(cool[0], 40));
			CHECK(near(cool[1], 128));
			CHECK(near(cool[2], 180));
			CHECK(cool[3] == 255);
			// The extension changes nothing about the decode: the same bytes cook identically from memory.
			const Result<Buffer> fromMemory = TextureImporter::ImportTextureFromMemory(ReadTextureFixture("Baseline.jpeg"), UncompressedColor, "Baseline.jpg");
			REQUIRE_MESSAGE(fromMemory.has_value(), fromMemory.error().ToString());
			CHECK(*fromMemory == imported->Artifacts.front().Cooked);
		}

		TEST_CASE("TextureImporter: every texture fixture imports identically twice in every usage")
		{
			Result<std::vector<std::string>> fixtures = Test::ListTestDataFiles("Assets/Textures", { ".png", ".jpg", ".jpeg", ".bmp", ".tga" });
			REQUIRE(fixtures.has_value());
			CHECK(fixtures->size() >= 14);
			for (const std::string& path : *fixtures)
			{
				if (path.ends_with("Truncated.png"))
					continue;
				CAPTURE(path);
				Result<Buffer> encoded = FileSystem::ReadFile(Test::GetTestDataPath(path));
				REQUIRE(encoded.has_value());
				for (const TextureUsage usage : { TextureUsage::Color, TextureUsage::Linear, TextureUsage::NormalMap })
				{
					for (const TextureCompression compression : { TextureCompression::Auto, TextureCompression::None })
					{
						const TextureImportSettings settings{ .Usage = usage, .GenerateMips = true, .Compression = compression };
						const Result<Buffer> first = TextureImporter::ImportTextureFromMemory(*encoded, settings, path);
						const Result<Buffer> second = TextureImporter::ImportTextureFromMemory(*encoded, settings, path);
						REQUIRE_MESSAGE(first.has_value(), first.error().ToString());
						REQUIRE(second.has_value());
						CHECK(*first == *second);
						const Result<AssetRef<TextureData>> texture = LoadCookedTexture(*first);
						REQUIRE(texture.has_value());
						CHECK((*texture)->Mips.size() == ComputeFullMipCount((*texture)->Width, (*texture)->Height));
						CHECK(GetTextureBlockCodec((*texture)->Format).has_value() == (compression == TextureCompression::Auto));
					}
				}
			}
		}

		TEST_CASE("TextureImporter: settings come from the registry and invalid settings fail")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Tile.png", Test::MakeTestPng(4, 4, 3));
			Result<ImportResult> invalid = ImportTexture(fixture, "Assets/Tile.png", "Bump");
			REQUIRE_FALSE(invalid.has_value());
			CHECK(invalid.error().GetCode() == ErrorCode::Validation);
			CHECK(invalid.error().ToString().find("Tile.png") != std::string::npos);

			const StructInfo* settings = fixture.GetRegistry().FindStruct("TextureImportSettings");
			REQUIRE(settings != nullptr);
			CHECK(settings->FindField("Usage") != nullptr);
			CHECK(settings->FindField("GenerateMips") != nullptr);
			CHECK(settings->FindField("Compression") != nullptr);
			REQUIRE(fixture.GetRegistry().FindEnum<TextureUsage>() != nullptr);
			CHECK(fixture.GetRegistry().FindEnum<TextureUsage>()->GetEntries().size() == 3);
			REQUIRE(fixture.GetRegistry().FindEnum<TextureCompression>() != nullptr);
			CHECK(fixture.GetRegistry().FindEnum<TextureCompression>()->GetEntries().size() == 2);

			// M23 (decision 13): a .meta written before version 2 has no Compression and imports as Auto; None and Auto are
			// read by name, anything else fails.
			const auto importedFormat = [&fixture](std::optional<std::string_view> compression)
			{
				Result<ImportResult> imported = ImportTexture(fixture, "Assets/Tile.png", "Color", compression);
				REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
				return LoadMainTexture(*imported)->Format;
			};
			CHECK(importedFormat(std::nullopt) == TextureFormat::BC7Srgb);
			CHECK(importedFormat("Auto") == TextureFormat::BC7Srgb);
			CHECK(importedFormat("None") == TextureFormat::RGBA8Srgb);
			Result<ImportResult> lossy = ImportTexture(fixture, "Assets/Tile.png", "Color", "Lossy");
			REQUIRE_FALSE(lossy.has_value());
			CHECK(lossy.error().GetCode() == ErrorCode::Validation);
		}
	}

}
