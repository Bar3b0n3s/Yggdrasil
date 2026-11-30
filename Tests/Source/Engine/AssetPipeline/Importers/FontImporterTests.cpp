#include "TestsPCH.h"

#include "Engine/AssetPipeline/Importers/FontImporter.h"

#include "Engine/Asset/CookedFormat.h"
#include "Engine/Asset/FontData.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Hash.h"
#include "Support/AssetTestFixture.h"
#include "Support/Fuzz.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace {

		// HashGlyphFields of version 2's atlases (imstb_truetype.h) for Inter at 48 pixels per em with spread 8: the committed
		// TrueType font and the pinned CFF fixture (Docs/Decisions/0030-m19-contract.md decision 23). Version 3
		// (stb_truetype.h) keeps both. Recorded by the review of C22.3 from atlases whose whole pixels still hashed as
		// version 2's did (0x66f83cc4b7cca3c8 and 0x1c5d3945b145bec0, checked in the same run), so they hold version 2's
		// fields wherever a later version packs them.
		constexpr uint64_t InterTrueTypeFieldsHash = 0xd380590e9d9eedd0ull;
		constexpr uint64_t InterCffFieldsHash = 0xc95eb57eae625ca4ull;
		// The XXH64 of Inter's whole atlas at version 5 (Docs/Decisions/0033-m22-contract.md decision 44 and the lead's
		// decision 2 of the review of C22.3): it adds the glyphs Inter's default features reach, so the atlas changes
		// deliberately. Stream S, which implements version 5, recorded the value its Debug run baked, and its Release run
		// baked the same.
		constexpr uint64_t InterTrueTypeShapingAtlasHash = 0x5b79309044d6d4e8ull;
		// M53 (Docs/Decisions/0072-m53-fonts-from-text.md decision 3E): the digest of the cooked FontData payloads of
		// UnchangedSettingsFonts, measured from FontImporter version 5 (the tree before M53's bake changed, its Debug run) so
		// version 6 must bake every one byte for byte.
		constexpr uint64_t Version5PayloadsHash = 0xc19d9c8922343b29ull;

		// The committed Inter-Regular.ttf (Resources/Fonts, SIL OFL).
		Buffer ReadInter()
		{
			Result<Buffer> font = FileSystem::ReadFile(Test::GetRepositoryRoot() / "Resources/Fonts/Inter-Regular.ttf");
			REQUIRE_MESSAGE(font.has_value(), font.error().ToString());
			return std::move(*font);
		}

		// A committed font fixture of Tests/Data/Assets/Fonts: Glyphs.ttf (MakeFormatFixtures.py), or Inter-Regular.otf or a
		// Noto font (pinned by FetchAssets.py fixture).
		Buffer ReadFontFixture(std::string_view name)
		{
			Result<Buffer> font = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Fonts") / std::string(name));
			REQUIRE_MESSAGE(font.has_value(), font.error().ToString());
			return std::move(*font);
		}

		// Big-endian reads of a fixture font's bytes, for the cases that damage one.
		uint32_t ReadFontU8(std::span<const std::byte> font, size_t offset)
		{
			return std::to_integer<uint32_t>(font[offset]);
		}

		uint32_t ReadFontU16(std::span<const std::byte> font, size_t offset)
		{
			return (ReadFontU8(font, offset) << 8) | ReadFontU8(font, offset + 1);
		}

		uint32_t ReadFontU32(std::span<const std::byte> font, size_t offset)
		{
			return (ReadFontU16(font, offset) << 16) | ReadFontU16(font, offset + 2);
		}

		// Overwrites the bytes of `font` from `offset` on with `values`.
		void WriteFontBytes(Buffer& font, size_t offset, std::initializer_list<uint8_t> values)
		{
			REQUIRE(offset + values.size() <= font.size());
			std::ranges::transform(values, font.begin() + static_cast<std::ptrdiff_t>(offset), [](uint8_t value)
			{
				return std::byte{ value };
			});
		}

		// The file offset of the table `tag` of the sfnt `font`.
		size_t FindFontTable(std::span<const std::byte> font, std::string_view tag)
		{
			const uint32_t tableCount = ReadFontU16(font, 4);
			for (uint32_t table = 0; table < tableCount; ++table)
			{
				const size_t record = 12 + 16 * table;
				if (std::memcmp(font.data() + record, tag.data(), 4) == 0)
					return ReadFontU32(font, record + 8);
			}
			FAIL("the font has no '", std::string(tag), "' table");
			return 0;
		}

		// Element `element` of the CFF INDEX at `index` (relative to the CFF table at `cff` of `font`): its first byte in the
		// file and its size.
		std::pair<size_t, size_t> GetCffIndexElement(std::span<const std::byte> font, size_t cff, size_t index, uint32_t element)
		{
			const size_t at = cff + index;
			const uint32_t count = ReadFontU16(font, at);
			const uint32_t offsetSize = ReadFontU8(font, at + 2);
			REQUIRE(element < count);
			const auto offset = [font, at, offsetSize](uint32_t which)
			{
				size_t value = 0;
				for (uint32_t digit = 0; digit < offsetSize; ++digit)
					value = (value << 8) | ReadFontU8(font, at + 3 + which * offsetSize + digit);
				return value;
			};
			const size_t data = at + 3 + (count + 1) * offsetSize - 1;
			return { data + offset(element), offset(element + 1) - offset(element) };
		}

		// Glyphs.ttf with its cmap replaced in place by one format 13 (many-to-one) subtable that maps the space and O to
		// their glyphs (1 and 3) and every codepoint of [first, last] to A (glyph 2): a font with as many codepoints as a CJK
		// block, each drawing the same glyph, so a range's cost is its codepoint count. The new cmap (64 bytes: the header,
		// one Windows UCS-4 record, the subtable's 16-byte header and three 12-byte groups) is shorter than the generated
		// one, whose table record gets the new length.
		Buffer MakeManyToOneFont(uint32_t first, uint32_t last)
		{
			Buffer font = ReadFontFixture("Glyphs.ttf");
			std::vector<uint8_t> cmap;
			const auto u16 = [&cmap](uint32_t value)
			{
				cmap.push_back(static_cast<uint8_t>(value >> 8));
				cmap.push_back(static_cast<uint8_t>(value & 0xFF));
			};
			const auto u32 = [&u16](uint32_t value)
			{
				u16(value >> 16);
				u16(value & 0xFFFF);
			};
			u16(0);  // version
			u16(1);  // one encoding record
			u16(3);  // Windows
			u16(10); // UCS-4
			u32(12); // the subtable's offset
			u16(13); // format 13: every codepoint of a group maps to its one glyph
			u16(0);
			u32(16 + 12 * 3);
			u32(0); // language
			u32(3); // groups, sorted by their first codepoint
			const std::array<std::array<uint32_t, 3>, 3> groups = { { { 0x20, 0x20, 1 }, { 0x4F, 0x4F, 3 }, { first, last, 2 } } };
			for (const std::array<uint32_t, 3>& group : groups)
			{
				for (const uint32_t value : group)
					u32(value);
			}
			const uint32_t tableCount = ReadFontU16(font, 4);
			for (uint32_t table = 0; table < tableCount; ++table)
			{
				const size_t record = 12 + 16 * table;
				if (std::memcmp(font.data() + record, "cmap", 4) != 0)
					continue;
				const size_t offset = ReadFontU32(font, record + 8);
				REQUIRE(ReadFontU32(font, record + 12) >= cmap.size());
				std::ranges::transform(cmap, font.begin() + static_cast<std::ptrdiff_t>(offset), [](uint8_t value)
				{
					return std::byte{ value };
				});
				const auto length = static_cast<uint32_t>(cmap.size());
				WriteFontBytes(font, record + 12,
					{ static_cast<uint8_t>(length >> 24), static_cast<uint8_t>((length >> 16) & 0xFF), static_cast<uint8_t>((length >> 8) & 0xFF),
						static_cast<uint8_t>(length & 0xFF) });
				return font;
			}
			FAIL("Glyphs.ttf has no 'cmap' table");
			return font;
		}

		// The handle of every font the cases import (ImportFontBytes).
		constexpr AssetHandle ImportedFontHandle{ 0xf0e7000000000001ull };

		// Imports the bytes `font` as project://Assets/Fonts/<name> with `settings` (a JSON object, or null for the
		// defaults), without writing them to the project.
		Result<ImportResult> ImportFontBytes(Test::AssetTestFixture& fixture, std::string_view name, std::span<const std::byte> font, const Json& settings)
		{
			const std::string relative = std::string("Assets/Fonts/") + std::string(name);
			AssetMetadata metadata;
			metadata.Handle = ImportedFontHandle;
			metadata.Type = AssetType::Font;
			metadata.Importer = std::string(FontImporter::Id);
			metadata.ImporterVersion = FontImporter::Version;
			metadata.Settings = VariantValue(settings);
			ImportContext context({
				.Vfs = &fixture.GetVfs(),
				.SourcePath = fixture.ProjectPath(relative),
				.SourceBytes = font,
				.Settings = VariantValue(settings),
				.Registry = &fixture.GetRegistry(),
				.Assets = {},
				.EnvironmentBaker = nullptr,
				.ScriptDiagnostics = nullptr,
			});
			return FontImporter().Import(context, metadata);
		}

		// Imports `font` as project://Assets/Fonts/<name> with `settings`, written to the project and read back first.
		Result<ImportResult> ImportFont(Test::AssetTestFixture& fixture, std::string_view name, std::span<const std::byte> font, const Json& settings)
		{
			const std::string relative = std::string("Assets/Fonts/") + std::string(name);
			fixture.WriteProjectFile(relative, font);
			const Buffer bytes = fixture.ReadProjectFile(relative);
			return ImportFontBytes(fixture, name, bytes, settings);
		}

		// Imports Inter with the default settings.
		Result<ImportResult> ImportInter(Test::AssetTestFixture& fixture)
		{
			Json settings = Json::object();
			settings["PixelSize"] = 48.0;
			settings["Spread"] = 8.0;
			return ImportFont(fixture, "Inter-Regular.ttf", ReadInter(), settings);
		}

		// M53 (Docs/Decisions/0072-m53-fonts-from-text.md decision 3E): a string table of the project an import can gather
		// from, and what one import with them read and looked up.
		struct ProjectStringTable
		{
			AssetHandle Handle{};
			std::string Path{}; // project-relative
			AssetType Type = AssetType::StringTable;
			AssetMetaKind Kind = AssetMetaKind::Asset;
		};

		struct TableImport
		{
			Result<ImportResult> Imported{};
			std::vector<ImportDependencyRead> Reads{};
			std::vector<ImportAssetLookup> Lookups{};
		};

		// The Dialogue fixture's handle in the cases below, and a second table's.
		constexpr AssetHandle DialogueTableHandle{ 0x5D1A0001ull };
		constexpr AssetHandle MenuTableHandle{ 0x5D1A0002ull };

		// The Dialogue fixture (Tests/Data/Assets/StringTables: en-US, de and ja; "Hud.Score" without ja, "Hud.Empty" en-US
		// alone) as project text.
		std::string ReadDialogueTable()
		{
			Result<Buffer> text = FileSystem::ReadFile(Test::GetTestDataPath("Assets/StringTables") / "Dialogue.stringtable");
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			return std::string(AsStringView(*text));
		}

		// Imports `font` as project://Assets/Fonts/<name> with `settings`, the project's registered assets being `tables`
		// (each written to the project with its text from `texts`, in order; an entry without text is registered only).
		TableImport ImportFontWithTables(Test::AssetTestFixture& fixture, std::string_view name, std::span<const std::byte> font, const Json& settings,
			std::span<const ProjectStringTable> tables, std::span<const std::string> texts)
		{
			std::vector<ImportAssetLookupEntry> assets;
			for (size_t index = 0; index < tables.size(); ++index)
			{
				if (index < texts.size() && !texts[index].empty())
					fixture.WriteProjectText(tables[index].Path, texts[index]);
				assets.push_back({ .SourcePath = fixture.ProjectPath(tables[index].Path),
					.Handle = tables[index].Handle,
					.Kind = tables[index].Kind,
					.Type = tables[index].Kind == AssetMetaKind::Asset ? tables[index].Type : AssetType::None,
					.Owner = tables[index].Kind == AssetMetaKind::Asset ? AssetHandle() : ImportedFontHandle });
			}
			std::ranges::sort(assets, {}, &ImportAssetLookupEntry::SourcePath);
			const std::string relative = std::string("Assets/Fonts/") + std::string(name);
			fixture.WriteProjectFile(relative, font);
			const Buffer bytes = fixture.ReadProjectFile(relative);
			AssetMetadata metadata;
			metadata.Handle = ImportedFontHandle;
			metadata.Type = AssetType::Font;
			metadata.Importer = std::string(FontImporter::Id);
			metadata.ImporterVersion = FontImporter::Version;
			metadata.Settings = VariantValue(settings);
			ImportContext context({
				.Vfs = &fixture.GetVfs(),
				.SourcePath = fixture.ProjectPath(relative),
				.SourceBytes = bytes,
				.Settings = VariantValue(settings),
				.Registry = &fixture.GetRegistry(),
				.Assets = assets,
				.EnvironmentBaker = nullptr,
				.ScriptDiagnostics = nullptr,
			});
			TableImport result{ .Imported = FontImporter().Import(context, metadata) };
			result.Reads = context.GetDependencyReads();
			result.Lookups = context.GetLookups();
			return result;
		}

		// The Dialogue table alone, at Assets/Text/Dialogue.stringtable.
		TableImport ImportWithDialogue(Test::AssetTestFixture& fixture, std::string_view name, std::span<const std::byte> font, const Json& settings)
		{
			const std::array<ProjectStringTable, 1> tables = { ProjectStringTable{ .Handle = DialogueTableHandle, .Path = "Assets/Text/Dialogue.stringtable" } };
			const std::array<std::string, 1> texts = { ReadDialogueTable() };
			return ImportFontWithTables(fixture, name, font, settings, tables, texts);
		}

		// The codepoints above Latin-1 that `font` baked a glyph for, in its glyph order.
		std::vector<uint32_t> GetBakedCodepointsBeyondLatin1(const FontData& font)
		{
			std::vector<uint32_t> codepoints;
			for (const FontGlyph& glyph : font.Glyphs)
			{
				if (glyph.Codepoint > 0xFF)
					codepoints.push_back(glyph.Codepoint);
			}
			return codepoints;
		}

		AssetRef<FontData> LoadFont(const ImportResult& result)
		{
			REQUIRE(result.Artifacts.size() == 1);
			Result<AssetRef<FontData>> font = LoadCookedFont(result.Artifacts.front().Cooked);
			REQUIRE_MESSAGE(font.has_value(), font.error().ToString());
			return std::move(*font);
		}

		// The digest of a font's codepoint glyphs' distance fields, wherever its atlas packs them: in codepoint order
		// (FontData::Glyphs), each glyph's codepoint, its field's width and height in atlas pixels, then the field's rows.
		uint64_t HashGlyphFields(const FontData& font)
		{
			const auto toPixel = [](float coordinate, uint32_t size)
			{
				return static_cast<uint32_t>(std::lround(coordinate * static_cast<float>(size)));
			};
			const std::span<const std::byte> pixels(font.AtlasPixels);
			XXH64Hasher hasher;
			for (const FontGlyph& glyph : font.Glyphs)
			{
				const uint32_t left = toPixel(glyph.AtlasMin.x, font.AtlasWidth);
				const uint32_t top = toPixel(glyph.AtlasMin.y, font.AtlasHeight);
				const uint32_t right = toPixel(glyph.AtlasMax.x, font.AtlasWidth);
				const uint32_t bottom = toPixel(glyph.AtlasMax.y, font.AtlasHeight);
				hasher.UpdateU64(glyph.Codepoint);
				hasher.UpdateU64(right - left);
				hasher.UpdateU64(bottom - top);
				for (uint32_t row = top; row < bottom; ++row)
					hasher.Update(pixels.subspan(static_cast<size_t>(row) * font.AtlasWidth + left, right - left));
			}
			return hasher.Digest();
		}

		// The kerning adjustment of (first, second), or 0 when the font lists none.
		float GetKerning(const FontData& font, uint32_t first, uint32_t second)
		{
			const auto found = std::ranges::find_if(font.Kerning, [first, second](const FontKerningPair& pair)
			{
				return pair.First == first && pair.Second == second;
			});
			return found == font.Kerning.end() ? 0.0f : found->Advance;
		}

		// The atlas value at the normalized atlas coordinate `uv`.
		uint8_t SampleAtlas(const FontData& font, glm::vec2 uv)
		{
			const uint32_t x = std::min(font.AtlasWidth - 1, static_cast<uint32_t>(uv.x * static_cast<float>(font.AtlasWidth)));
			const uint32_t y = std::min(font.AtlasHeight - 1, static_cast<uint32_t>(uv.y * static_cast<float>(font.AtlasHeight)));
			return std::to_integer<uint8_t>(font.AtlasPixels[static_cast<size_t>(y) * font.AtlasWidth + x]);
		}

		// The atlas value at the normalized atlas coordinate `uv`, interpolated bilinearly between texel centres.
		float SampleAtlasBilinear(const FontData& font, glm::vec2 uv)
		{
			const float x = uv.x * static_cast<float>(font.AtlasWidth) - 0.5f;
			const float y = uv.y * static_cast<float>(font.AtlasHeight) - 0.5f;
			const float left = std::floor(x);
			const float top = std::floor(y);
			const auto texel = [&font](float column, float row)
			{
				const uint32_t tx = static_cast<uint32_t>(std::clamp(column, 0.0f, static_cast<float>(font.AtlasWidth - 1)));
				const uint32_t ty = static_cast<uint32_t>(std::clamp(row, 0.0f, static_cast<float>(font.AtlasHeight - 1)));
				return static_cast<float>(std::to_integer<uint8_t>(font.AtlasPixels[static_cast<size_t>(ty) * font.AtlasWidth + tx]));
			};
			const float fx = x - left;
			const float fy = y - top;
			const float upper = texel(left, top) * (1.0f - fx) + texel(left + 1.0f, top) * fx;
			const float lower = texel(left, top + 1.0f) * (1.0f - fx) + texel(left + 1.0f, top + 1.0f) * fx;
			return upper * (1.0f - fy) + lower * fy;
		}

		// The distance field of `glyph` at the em-space point `plane` (y up), sampled bilinearly from the atlas.
		float SampleGlyph(const FontData& font, const FontGlyph& glyph, glm::vec2 plane)
		{
			const glm::vec2 t = (plane - glyph.PlaneMin) / (glyph.PlaneMax - glyph.PlaneMin);
			// Plane y grows up, atlas y down.
			return SampleAtlasBilinear(font, glm::vec2(glyph.AtlasMin.x + t.x * (glyph.AtlasMax.x - glyph.AtlasMin.x), glyph.AtlasMax.y - t.y * (glyph.AtlasMax.y - glyph.AtlasMin.y)));
		}

	}

	TEST_SUITE("AssetPipeline")
	{
		TEST_CASE("FontImporter: 200 seeded mutations of TrueType and OpenType fonts never crash" * doctest::test_suite(Test::FuzzSuite))
		{
			// The guard stb_truetype relies on (ValidateTrueTypeTables, which FontImporter::ValidateSource and the import's
			// TrueTypeFont::Open run) must refuse every font stb_truetype would read out of bounds or assert on, and version 5's
			// shaping steps (C22.3, decision 44: HarfBuzz's closure of the glyphs the default features reach, the glyph
			// indices and units per em, and the subset it embeds) must take whatever passes it. Each mutation is imported from
			// memory at the smallest settings, so a font that passes opens, answers its metrics and kerning, rasterizes every
			// glyph of the character set it has, and is shaped and subset. The seeds: Glyphs.ttf (quadratic outlines, legacy
			// kerning, five glyphs, no layout tables) six iterations in eight; the pinned Inter OTF (CFF outlines, GSUB and GPOS)
			// one in eight; and one in eight the Noto Sans Hebrew fixture (TrueType outlines, a GSUB, and a GPOS that places its
			// points: W22.3's review) with its letters and points, so the closure and the subset see a real font's layout
			// lookups, and a sample holds an accepted font of a seed with layout tables. Every other iteration of the first two
			// (by index, so the mutations stay those of the seed) adds version 4's Ranges, Greek capitals and a
			// supplementary-plane block, whose lookups reach the cmap's ranges beyond Latin-1.
			const std::array<Buffer, 3> seeds = { ReadFontFixture("Glyphs.ttf"), ReadFontFixture("Inter-Regular.otf"),
				ReadFontFixture("NotoSansHebrew-Regular.ttf") };
			Test::AssetTestFixture fixture;
			Json settings = Json::object();
			settings["PixelSize"] = 16.0;
			settings["Spread"] = 1.0;
			Json withRanges = settings;
			withRanges["Ranges"] = Json::array({ Json{ { "First", 0x0391 }, { "Last", 0x03A9 } }, Json{ { "First", 0x1F600 }, { "Last", 0x1F64F } } });
			Json hebrew = settings;
			hebrew["Ranges"] = Json::array({ Json{ { "First", 0x0591 }, { "Last", 0x05F4 } } });
			const std::array<Json, 3> imports = { settings, withRanges, hebrew };
			// The accepted fonts of the seeds with layout tables (Inter and the Hebrew fixture), shaped and subset.
			uint64_t layoutAccepted = 0;
			const Test::FuzzRun run = Test::RunFuzzCase(0xF0A7, 200, [&seeds, &fixture, &imports, &layoutAccepted](Random& random, uint64_t index)
			{
				// The seed of each of eight draws: Inter for the first, the Hebrew fixture for the second, Glyphs.ttf for the rest.
				constexpr std::array<size_t, 8> SeedOfDraw = { 1, 2, 0, 0, 0, 0, 0, 0 };
				const size_t seed = SeedOfDraw[static_cast<size_t>(random.RangeInt(0, 7))];
				Buffer mutated = seeds[seed];
				Test::MutateBytes(mutated, random);
				const Status validated = FontImporter::ValidateSource(mutated);
				const Json& settingsOfSeed = imports[seed == 2 ? size_t{ 2 } : static_cast<size_t>(index % 2)];
				const Result<ImportResult> imported = ImportFontBytes(fixture, "Fuzz.otf", mutated, settingsOfSeed);
				if (!imported.has_value())
				{
					CHECK_MESSAGE(imported.error().GetCode() == ErrorCode::ImportFailed, imported.error().ToString());
					return false;
				}
				CHECK(validated.has_value());
				REQUIRE(imported->Artifacts.size() == 1);
				const Result<AssetRef<FontData>> font = LoadCookedFont(imported->Artifacts.front().Cooked);
				CHECK_MESSAGE(font.has_value(), font.error().ToString());
				if (seed != 0 && font.has_value() && !(*font)->ShapingSource.empty())
					++layoutAccepted;
				return true;
			});
			if (Test::IsFuzzSample(run.Range))
			{
				CHECK(run.Counts.Rejected > 0);
				CHECK(run.Counts.Accepted > 0);
				CHECK(layoutAccepted > 0);
			}
		}

		TEST_CASE("FontImporter: Inter imports ASCII and Latin-1 into an SDF atlas")
		{
			Test::AssetTestFixture fixture;
			Result<ImportResult> imported = ImportInter(fixture);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			REQUIRE(imported->Artifacts.size() == 1);
			CHECK(imported->Artifacts.front().Type == AssetType::Font);
			CHECK(imported->Dependencies.empty());
			Result<AssetRef<FontData>> font = LoadCookedFont(imported->Artifacts.front().Cooked);
			REQUIRE_MESSAGE(font.has_value(), font.error().ToString());
			CHECK((*font)->PixelSize == 48.0f);
			CHECK((*font)->Spread == 8.0f);
			for (uint32_t codepoint = 0x20; codepoint <= 0x7E; ++codepoint)
				CHECK(FindGlyph(**font, codepoint) != nullptr);
			CHECK(FindGlyph(**font, 0xE9) != nullptr);   // é
			CHECK(FindGlyph(**font, 0x0100) == nullptr); // outside Latin-1
			CHECK(FindGlyph(**font, 0x7F) == nullptr);   // DEL is not in the character set
			REQUIRE(FindGlyph(**font, ' ') != nullptr);
			CHECK(FindGlyph(**font, ' ')->PlaneMin == FindGlyph(**font, ' ')->PlaneMax);
			CHECK(FindGlyph(**font, ' ')->Advance > 0.0f);
			CHECK((*font)->Ascent > 0.0f);
			CHECK((*font)->Descent < 0.0f);
			CHECK((*font)->AtlasWidth == (*font)->AtlasHeight);
			CHECK(std::has_single_bit((*font)->AtlasWidth));
		}

		TEST_CASE("FontImporter: glyph rectangles match the atlas and the field is inside-positive")
		{
			Test::AssetTestFixture fixture;
			Result<ImportResult> imported = ImportInter(fixture);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported);

			const FontGlyph* letter = FindGlyph(*font, 'H');
			REQUIRE(letter != nullptr);
			// Atlas and plane rectangles describe the same pixels: PixelSize atlas pixels per em.
			const glm::vec2 atlasPixels = (letter->AtlasMax - letter->AtlasMin) * glm::vec2(static_cast<float>(font->AtlasWidth), static_cast<float>(font->AtlasHeight));
			const glm::vec2 planePixels = (letter->PlaneMax - letter->PlaneMin) * font->PixelSize;
			CHECK(atlasPixels.x == doctest::Approx(planePixels.x));
			CHECK(atlasPixels.y == doctest::Approx(planePixels.y));
			// The padding holds the full spread (8 pixels): the rectangle's corner is far outside the outline, while the
			// texel 2 pixels into the left stem of 'H' (8 pixels of padding, then the stem), half way up, is inside.
			CHECK(SampleAtlas(*font, letter->AtlasMin) < 16);
			CHECK(letter->PlaneMin.y < 0.0f);
			CHECK(letter->PlaneMax.y > 0.6f);
			const glm::vec2 stem(letter->AtlasMin.x + 10.0f / static_cast<float>(font->AtlasWidth), (letter->AtlasMin.y + letter->AtlasMax.y) * 0.5f);
			CHECK(SampleAtlas(*font, stem) > 128);

			// Inter kerns 'A' before 'V' (GPOS, inside an extension lookup) and never 'H' before 'H'.
			CHECK(GetKerning(*font, 'A', 'V') < 0.0f);
			CHECK(GetKerning(*font, 'H', 'H') == 0.0f);
			CHECK(std::ranges::is_sorted(font->Kerning, {}, [](const FontKerningPair& pair)
			{
				return std::pair(pair.First, pair.Second);
			}));
			CHECK(font->Kerning.size() > 100);
		}

		TEST_CASE("FontImporter: the atlas is deterministic and invalid fonts fail")
		{
			Test::AssetTestFixture fixture;
			Result<ImportResult> first = ImportInter(fixture);
			Result<ImportResult> second = ImportInter(fixture);
			REQUIRE(first.has_value());
			REQUIRE(second.has_value());
			CHECK(first->Artifacts.front().Cooked == second->Artifacts.front().Cooked);

			fixture.WriteProjectText("Assets/Fonts/Broken.ttf", "not a font");
			const Buffer broken = fixture.ReadProjectFile("Assets/Fonts/Broken.ttf");
			AssetMetadata metadata;
			metadata.Handle = AssetHandle(0xf0e7000000000002ull);
			metadata.Type = AssetType::Font;
			metadata.Importer = std::string(FontImporter::Id);
			ImportContext context({
				.Vfs = &fixture.GetVfs(),
				.SourcePath = fixture.ProjectPath("Assets/Fonts/Broken.ttf"),
				.SourceBytes = broken,
				.Settings = VariantValue(Json::object()),
				.Registry = &fixture.GetRegistry(),
				.Assets = {},
				.EnvironmentBaker = nullptr,
				.ScriptDiagnostics = nullptr,
			});
			Result<ImportResult> failed = FontImporter().Import(context, metadata);
			REQUIRE_FALSE(failed.has_value());
			CHECK(failed.error().GetCode() == ErrorCode::ImportFailed);
		}

		TEST_CASE("FontImporter: truncated and damaged fonts fail with ImportFailed instead of being read out of bounds")
		{
			Test::AssetTestFixture fixture;
			const Buffer inter = ReadInter();
			const auto expectFailure = [&fixture](std::string_view name, std::span<const std::byte> bytes)
			{
				CAPTURE(std::string(name));
				Result<ImportResult> result = ImportFont(fixture, name, bytes, Json::object());
				REQUIRE_FALSE(result.has_value());
				CHECK(result.error().GetCode() == ErrorCode::ImportFailed);
				CHECK(result.error().ToString().find(name) != std::string::npos);
			};

			// Cut inside the table directory, and inside the last table.
			expectFailure("Header.ttf", std::span<const std::byte>(inter).first(40));
			expectFailure("Truncated.ttf", std::span<const std::byte>(inter).first(inter.size() / 2));

			// A table directory claiming far more tables than the file holds.
			Buffer tables = inter;
			tables[4] = std::byte{ 0x7F };
			expectFailure("Tables.ttf", tables);

			// A font collection signature.
			Buffer collection = inter;
			collection[0] = std::byte{ 't' };
			collection[1] = std::byte{ 't' };
			collection[2] = std::byte{ 'c' };
			collection[3] = std::byte{ 'f' };
			expectFailure("Collection.ttf", collection);
		}

		TEST_CASE("FontImporter: glyph outlines stb_truetype would read past, recurse into or assert on are refused at validation")
		{
			// Found by the FontImporter fuzz case under AddressSanitizer (Docs/Decisions/0024-m15-contract.md decision 13):
			// stb_truetype reads a glyph's flags and coordinates, a composite glyph's components and the point after a contour's
			// first without bounds checks. Each damaged Glyphs.ttf below passed validation before the outline checks; now
			// validation refuses it, so stb_truetype never reads it.
			const Buffer original = ReadFontFixture("Glyphs.ttf");
			REQUIRE(FontImporter::ValidateSource(original).has_value());
			// Glyphs.ttf: 5 glyphs with 16-bit locations; glyph 3 (two contours, 96 bytes) and glyph 4 (one contour, 44 bytes,
			// the last) are simple glyphs.
			const size_t glyf = FindFontTable(original, "glyf");
			const size_t loca = FindFontTable(original, "loca");
			const size_t head = FindFontTable(original, "head");
			// Glyphs.ttf with the start of glyph `glyph`'s description overwritten by `description` (its length stays).
			const auto patchGlyph = [&original, glyf, loca](uint32_t glyph, std::initializer_list<uint8_t> description)
			{
				Buffer font = original;
				const size_t begin = glyf + 2 * ReadFontU16(original, loca + 2 * glyph);
				const size_t end = glyf + 2 * ReadFontU16(original, loca + 2 * glyph + 2);
				REQUIRE(description.size() <= end - begin);
				WriteFontBytes(font, begin, description);
				return font;
			};
			Test::AssetTestFixture fixture;
			const auto expectRefused = [&fixture](std::string_view what, const Buffer& font, std::string_view message)
			{
				CAPTURE(std::string(what));
				const Status validated = FontImporter::ValidateSource(font);
				REQUIRE_FALSE(validated.has_value());
				CHECK(validated.error().GetCode() == ErrorCode::ImportFailed);
				CHECK(validated.error().GetMessageText().contains(message));
				const Result<ImportResult> imported = ImportFontBytes(fixture, "Damaged.ttf", font, Json::object());
				REQUIRE_FALSE(imported.has_value());
				CHECK(imported.error().GetMessageText().contains(message));
			};

			// One contour of 201 points, whose flags and coordinates the 44-byte glyph cannot hold.
			expectRefused("truncated points", patchGlyph(4, { 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 200, 0, 0 }), "glyph 4");
			// One contour of a single off-curve point: stb_truetype reads the point after it, past its outline.
			expectRefused("one off-curve point", patchGlyph(4, { 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0, 1, 0, 1 }),
				"one off-curve point");
			// Contour end points that do not increase.
			expectRefused("decreasing contours", patchGlyph(3, { 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 3 }), "do not increase");
			// A composite glyph whose component is itself: stb_truetype would recurse without end.
			expectRefused("component cycle", patchGlyph(3, { 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x02, 0, 3, 0, 0 }), "cycle");
			// A composite glyph placed by matching points, which stb_truetype asserts on.
			expectRefused("point matching", patchGlyph(3, { 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x00, 0, 0, 0, 0 }), "matching points");
			// One unit per em: a glyph's pixel size would not be bounded.
			Buffer units = original;
			units[head + 18] = std::byte{ 0 };
			units[head + 19] = std::byte{ 1 };
			expectRefused("one unit per em", units, "units per em");
		}

		TEST_CASE("FontImporter: a glyph box more than 2048 pixels on a side is refused before its distance field is allocated")
		{
			// TrueTypeFont::MaxGlyphBitmapSide: stb_truetype sizes a TrueType glyph's bitmap from the bounding box in its glyf
			// header, which validation does not bound, and the distance field costs a byte and a solve for every pixel, so a
			// header claiming a huge box would make the import allocate and solve billions of pixels. Glyphs.ttf here gets 1024
			// units per em, so at PixelSize 128 a unit is exactly 1/8 pixel and Spread 1 pads each side by one pixel, and glyph
			// 3 ('O', a box of 50,0 to 550,700 units) gets the box below: its field is ceil(xMax / 8) - floor(xMin / 8) + 2
			// pixels wide and ceil(-yMin / 8) - floor(-yMax / 8) + 2 tall.
			const Buffer original = ReadFontFixture("Glyphs.ttf");
			const size_t glyph3 = FindFontTable(original, "glyf") + 2 * ReadFontU16(original, FindFontTable(original, "loca") + 2 * 3);
			const size_t head = FindFontTable(original, "head");
			REQUIRE(ReadFontU16(original, glyph3 + 2) == 50);
			REQUIRE(ReadFontU16(original, glyph3 + 6) == 550);
			REQUIRE(ReadFontU16(original, glyph3 + 8) == 700);
			const auto withBox = [&original, glyph3, head](int16_t xMin, int16_t yMin, int16_t xMax, int16_t yMax)
			{
				Buffer font = original;
				font[head + 18] = std::byte{ 0x04 }; // 1024 units per em
				font[head + 19] = std::byte{ 0x00 };
				size_t offset = glyph3 + 2;
				for (const int16_t value : { xMin, yMin, xMax, yMax })
				{
					const auto bits = static_cast<uint16_t>(value);
					font[offset++] = static_cast<std::byte>(bits >> 8);
					font[offset++] = static_cast<std::byte>(bits & 0xFF);
				}
				return font;
			};
			Test::AssetTestFixture fixture;
			Json settings = Json::object();
			settings["PixelSize"] = 128.0;
			settings["Spread"] = 1.0;

			// Exactly 2048 pixels wide (0 to 2046, padded): imported, at that size.
			const Result<ImportResult> widest = ImportFontBytes(fixture, "Widest.ttf", withBox(0, 0, 16368, 8), settings);
			REQUIRE_MESSAGE(widest.has_value(), widest.error().ToString());
			const AssetRef<FontData> font = LoadFont(*widest);
			const FontGlyph* letter = FindGlyph(*font, 'O');
			REQUIRE(letter != nullptr);
			CHECK((letter->AtlasMax.x - letter->AtlasMin.x) * static_cast<float>(font->AtlasWidth) == doctest::Approx(2048.0f));

			// One pixel wider, then one pixel taller than that: refused with the import's location, before stb_truetype reads
			// the outline (REQUIRE: without the check the next case would solve a field of 8192 x 8192 pixels).
			const auto expectRefused = [&fixture, &settings](std::string_view name, const Buffer& bytes, std::string_view message)
			{
				CAPTURE(std::string(name));
				const Result<ImportResult> imported = ImportFontBytes(fixture, name, bytes, settings);
				REQUIRE_FALSE(imported.has_value());
				CHECK(imported.error().GetCode() == ErrorCode::ImportFailed);
				CHECK_MESSAGE(imported.error().GetMessageText().contains(message), imported.error().ToString());
				CHECK(imported.error().ToString().contains(name));
				CHECK(imported.error().ToString().contains("U+004F"));
			};
			expectRefused("Wider.ttf", withBox(0, 0, 16376, 8), "glyph 3 would be a 2049x3 pixel distance field; at most 2048 pixels on a side");
			expectRefused("Taller.ttf", withBox(0, -16376, 8, 0), "glyph 3 would be a 3x2049 pixel distance field");
			// The whole 16-bit range of the header.
			expectRefused("Huge.ttf", withBox(-32768, -32768, 32767, 32767), "glyph 3 would be a 8194x8194 pixel distance field");
		}

		TEST_CASE("FontImporter: CFF structures and charstrings stb_truetype would read past or assert on are refused at validation")
		{
			// Found by the FontImporter fuzz case (Docs/Decisions/0024-m15-contract.md decision 13): stb_truetype views a CFF
			// table through a 512 MiB buffer, asserts on INDEX and DICT encodings and on a hint mask past the end of a
			// charstring, reads the vertex before an outline that starts with a line, and runs nested subroutine calls without
			// a limit on their work. Each damaged Inter OTF below passed validation before the CFF checks; now validation (and
			// so the import) refuses it, so stb_truetype never reads it.
			const Buffer original = ReadFontFixture("Inter-Regular.otf");
			REQUIRE(FontImporter::ValidateSource(original).has_value());
			const size_t cff = FindFontTable(original, "CFF ");
			Test::AssetTestFixture fixture;
			// Each sub-case is checked on its own (a failed one does not stop the others), and a font that validation lets
			// through is never imported, since stb_truetype would read past or assert on it.
			const auto expectRefused = [&fixture](std::string_view what, const Buffer& font, std::string_view message)
			{
				CAPTURE(std::string(what));
				const Status validated = FontImporter::ValidateSource(font);
				CHECK_FALSE(validated.has_value());
				if (validated.has_value())
					return;
				CHECK(validated.error().GetCode() == ErrorCode::ImportFailed);
				CHECK_MESSAGE(validated.error().GetMessageText().contains(message), validated.error().ToString());
				const Result<ImportResult> imported = ImportFontBytes(fixture, "Damaged.otf", font, Json::object());
				CHECK_FALSE(imported.has_value());
				if (!imported.has_value())
					CHECK(imported.error().GetMessageText().contains(message));
			};

			// Inter-Regular.otf's CFF table: a 4-byte header and an 18-byte Name INDEX at 4 (one 13-byte name, offset size 1),
			// then the Top DICT INDEX at 22 with one 84-byte Top DICT at 27, the String INDEX, and the Global Subr INDEX at 29945
			// (490 subroutines, bias 107). The Top DICT holds UnderlinePosition (the two-byte operand 251 240, operator 12 3) at
			// 48 and UnderlineThickness (the two-byte operand 247 32, operator 12 4) at 52, operands nothing but the DICT
			// parser reads, and ends with Private (size 34 as one byte, a 32-bit offset, operator 18) at 98 and CharStrings (a
			// 32-bit offset, operator 17) at 105; the Private DICT ends with Subrs (34 as one byte, operator 19).
			REQUIRE(ReadFontU16(original, cff + 4) == 1);
			REQUIRE(ReadFontU8(original, cff + 6) == 1);
			REQUIRE(ReadFontU8(original, cff + 8) == 14);
			REQUIRE(ReadFontU16(original, cff + 22) == 1);
			REQUIRE(ReadFontU8(original, cff + 48) == 251);
			REQUIRE(ReadFontU8(original, cff + 50) == 12);
			REQUIRE(ReadFontU8(original, cff + 51) == 3);
			REQUIRE(ReadFontU8(original, cff + 52) == 247);
			REQUIRE(ReadFontU8(original, cff + 54) == 12);
			REQUIRE(ReadFontU8(original, cff + 55) == 4);
			REQUIRE(ReadFontU16(original, cff + 29945) == 490);
			REQUIRE(ReadFontU8(original, cff + 98) == 0xAD);
			REQUIRE(ReadFontU8(original, cff + 99) == 29);
			REQUIRE(ReadFontU8(original, cff + 104) == 18);
			REQUIRE(ReadFontU8(original, cff + 105) == 29);
			REQUIRE(ReadFontU8(original, cff + 110) == 17);
			const size_t privateDict = cff + ReadFontU32(original, cff + 100);
			REQUIRE(ReadFontU8(original, privateDict + 32) == 0xAD);
			REQUIRE(ReadFontU8(original, privateDict + 33) == 19);
			const size_t charStrings = ReadFontU32(original, cff + 106);

			// No Top DICT: stb_truetype asserts on reading element 0 of an empty INDEX. The check gives the message; without it
			// the empty Top DICT has no CharStrings and is refused all the same (defense in depth, TrueTypeTables.cpp).
			Buffer noTopDict = original;
			WriteFontBytes(noTopDict, cff + 22, { 0, 0 });
			expectRefused("no Top DICT", noTopDict, "no Top DICT");
			// The Name INDEX rewritten with the offset size 5 and the same length (one 5-byte name, "Inter", between the 5-byte
			// offsets 1 and 6), so the Top DICT INDEX stays at 22 and every other check passes: stb_truetype asserts on an offset
			// size outside 1 to 4, and only the offset-size check refuses this font.
			Buffer offsetSize = original;
			WriteFontBytes(offsetSize, cff + 4, { 0, 1, 5, 0, 0, 0, 0, 1, 0, 0, 0, 0, 6, 'I', 'n', 't', 'e', 'r' });
			expectRefused("offset size", offsetSize, "Name INDEX has offset size 5");
			// CharStrings given as a real number (30, nibbles ending in 0xF), which stb_truetype reads as an integer.
			Buffer realOperand = original;
			WriteFontBytes(realOperand, cff + 105, { 30 });
			WriteFontBytes(realOperand, cff + 109, { 0x3F });
			expectRefused("real operand", realOperand, "real number");
			// CharStrings far outside the table, inside stb_truetype's 512 MiB view of it.
			Buffer outside = original;
			WriteFontBytes(outside, cff + 106, { 0x07, 0xFF, 0xFF, 0xF0 });
			expectRefused("CharStrings outside", outside, "offset 134217712");
			// The reserved operand bytes in Top DICT operands that only the DICT parser reads, so every other check passes:
			// stb_truetype asserts on either byte when it skips the operands before the entry it looks up, and only the
			// reserved-byte check refuses these fonts. UnderlineThickness's operand becomes 31 (sized as one byte) and the
			// one-byte operand 0; UnderlinePosition's two-byte operand starts with 255 (sized as two bytes).
			Buffer reserved31 = original;
			WriteFontBytes(reserved31, cff + 52, { 31, 139 });
			expectRefused("reserved operand 31", reserved31, "reserved operand byte 31");
			Buffer reserved255 = original;
			WriteFontBytes(reserved255, cff + 48, { 255 });
			expectRefused("reserved operand 255", reserved255, "reserved operand byte 255");

			// Glyph 0's charstring replaced by stem hints (two operands and hstem, over and over) and a hint mask as its last
			// byte, whose mask bytes would lie past its end.
			const auto [glyph0, glyph0Size] = GetCffIndexElement(original, cff, charStrings, 0);
			REQUIRE(glyph0Size > 4);
			Buffer hintMask = original;
			for (size_t index = 0; index + 1 < glyph0Size; ++index)
				WriteFontBytes(hintMask, glyph0 + index, { index % 3 == 2 ? uint8_t{ 0x01 } : uint8_t{ 0x8B } });
			WriteFontBytes(hintMask, glyph0 + glyph0Size - 1, { 0x13 });
			expectRefused("hint mask", hintMask, "hint mask");
			// Glyph 0's charstring drawing a line (0 0 rlineto) before any moveto: its outline would start with a line, and
			// stb_truetype's winding test reads the vertex before every line.
			Buffer lineFirst = original;
			WriteFontBytes(lineFirst, glyph0, { 0x8B, 0x8B, 0x05, 0x0E });
			expectRefused("line before moveto", lineFirst, "draws before its first moveto");

			// Nine global subroutines each calling the next four times (the last just returns), called by glyph 0: 4^9 calls
			// within stb_truetype's nesting limit of 10.
			Buffer nested = original;
			std::vector<uint32_t> chain;
			for (uint32_t element = 0; element <= 214 && chain.size() < 9; ++element)
			{
				if (GetCffIndexElement(original, cff, 29945, element).second >= 9)
					chain.push_back(element);
			}
			REQUIRE(chain.size() == 9);
			// A one-byte operand pushing the subroutine number of element `element` (bias 107).
			const auto pushSubroutine = [](uint32_t element)
			{
				return static_cast<uint8_t>(static_cast<int32_t>(element) - 107 + 139);
			};
			for (size_t link = 0; link < chain.size(); ++link)
			{
				const size_t subroutine = GetCffIndexElement(original, cff, 29945, chain[link]).first;
				if (link + 1 == chain.size())
				{
					WriteFontBytes(nested, subroutine, { 0x0B });
					continue;
				}
				const uint8_t next = pushSubroutine(chain[link + 1]);
				WriteFontBytes(nested, subroutine, { next, 0x1D, next, 0x1D, next, 0x1D, next, 0x1D, 0x0B });
			}
			WriteFontBytes(nested, glyph0, { pushSubroutine(chain.front()), 0x1D, 0x0E });
			expectRefused("nested subroutines", nested, "more than 65536 operators");
		}

		TEST_CASE("FontImporter: a CID-keyed CFF font imports through its FDSelect and is refused when a glyph it leaves without a font dictionary calls a local subroutine")
		{
			// Docs/Decisions/0030-m19-contract.md decision 23: a CID-keyed font takes each glyph's local subroutines from the
			// font dictionary its FDSelect gives the glyph. stb_truetype.h asserts on a glyph that the FDSelect leaves without
			// one once it calls a local subroutine (stbtt__cid_get_glyph_subrs reads FDArray element -1), where Dear ImGui's
			// copy read no subroutines, so validation refuses that font. Inter's charstrings call no subroutine, so glyph 2
			// ('A') is first made to call a local subroutine rewritten to draw a 100-unit square. That font is then made
			// CID-keyed: the first 29 bytes of its Top DICT (the version, Notice, Copyright, FullName and FamilyName strings and
			// the underline metrics, which neither stb_truetype nor validation reads) become FDArray and FDSelect entries padded
			// with string entries, and the first 20 bytes of the String INDEX's data (glyph names) an FDArray of one font
			// dictionary, whose Private DICT, and so whose local subroutines, are the Top DICT's, and a format 3 FDSelect of one
			// range.
			const Buffer original = ReadFontFixture("Inter-Regular.otf");
			const size_t cff = FindFontTable(original, "CFF ");
			const uint32_t glyphCount = ReadFontU16(original, FindFontTable(original, "maxp") + 4);
			// The Top DICT spans 27 to 110 of the table (see the CFF case above): version (28 12 28, operator 0) first,
			// UnderlineThickness (247 32, operator 12 4) last of those 29 bytes, Private (size 34 as one byte, a 32-bit offset,
			// operator 18) at 98 and CharStrings (a 32-bit offset, operator 17) at 105; the Private DICT ends with Subrs (34 as
			// one byte, operator 19). The String INDEX follows the Top DICT at 111, with 2-byte offsets from 1.
			REQUIRE(ReadFontU8(original, cff + 27) == 28);
			REQUIRE(ReadFontU8(original, cff + 30) == 0);
			REQUIRE(ReadFontU8(original, cff + 52) == 247);
			REQUIRE(ReadFontU8(original, cff + 54) == 12);
			REQUIRE(ReadFontU8(original, cff + 55) == 4);
			REQUIRE(ReadFontU8(original, cff + 98) == 0xAD);
			REQUIRE(ReadFontU8(original, cff + 99) == 29);
			REQUIRE(ReadFontU8(original, cff + 104) == 18);
			REQUIRE(ReadFontU8(original, cff + 105) == 29);
			REQUIRE(ReadFontU8(original, cff + 110) == 17);
			const uint32_t privateDict = ReadFontU32(original, cff + 100);
			const uint32_t charStrings = ReadFontU32(original, cff + 106);
			REQUIRE(ReadFontU8(original, cff + privateDict + 32) == 0xAD);
			REQUIRE(ReadFontU8(original, cff + privateDict + 33) == 19);
			const uint32_t localSubrs = privateDict + 34;
			// Fewer than 1240 local subroutines: the bias is 107.
			REQUIRE(ReadFontU16(original, cff + localSubrs) < 1240);
			const uint32_t stringCount = ReadFontU16(original, cff + 111);
			REQUIRE(ReadFontU8(original, cff + 113) == 2);
			REQUIRE(ReadFontU16(original, cff + 114) == 1);
			REQUIRE(ReadFontU16(original, cff + 114 + 2 * stringCount) > 20);

			// Glyph 2 calls the first local subroutine (of the first 215, numbered by a one-byte operand) long enough for the
			// square: 0 0 rmoveto, 100 0 rlineto, 0 100 rlineto, -100 0 rlineto, endchar.
			uint32_t subroutine = 0;
			while (GetCffIndexElement(original, cff, localSubrs, subroutine).second < 13)
			{
				++subroutine;
				REQUIRE(subroutine <= 214);
			}
			Buffer square = original;
			WriteFontBytes(square, GetCffIndexElement(original, cff, localSubrs, subroutine).first, { 139, 139, 21, 239, 139, 5, 139, 239, 5, 39, 139, 5, 14 });
			// The subroutine's number (its index less the bias) as a one-byte operand, then callsubr.
			const auto [glyph2, glyph2Size] = GetCffIndexElement(original, cff, charStrings, 2);
			REQUIRE(glyph2Size >= 2);
			WriteFontBytes(square, glyph2, { static_cast<uint8_t>(139 + subroutine - 107), 0x0A });

			// The FDArray at the String INDEX's first data byte, the FDSelect after its 12 bytes (offsets in the table).
			const uint32_t fdArray = 114 + 2 * (stringCount + 1);
			const uint32_t fdSelect = fdArray + 12;
			const auto byteOf = [](uint32_t value, uint32_t shift)
			{
				return static_cast<uint8_t>((value >> shift) & 0xFF);
			};
			// That font, CID-keyed, with an FDSelect whose one range gives glyphs 0 to `coveredGlyphs` - 1 font dictionary 0.
			const auto makeCid = [&square, cff, privateDict, fdArray, fdSelect, &byteOf](uint32_t coveredGlyphs)
			{
				Buffer font = square;
				// FDArray and FDSelect (32-bit offsets, operators 12 36 and 12 37), then string 0 as version, Notice, Copyright and
				// FullName to fill the 29 bytes.
				WriteFontBytes(font, cff + 27, { 29, byteOf(fdArray, 24), byteOf(fdArray, 16), byteOf(fdArray, 8), byteOf(fdArray, 0), 12, 36 });
				WriteFontBytes(font, cff + 34, { 29, byteOf(fdSelect, 24), byteOf(fdSelect, 16), byteOf(fdSelect, 8), byteOf(fdSelect, 0), 12, 37 });
				WriteFontBytes(font, cff + 41, { 28, 0, 0, 0, 28, 0, 0, 1, 28, 0, 0, 12, 0, 139, 2 });
				// One element of 7 bytes (offset size 1): Private, the Top DICT's.
				WriteFontBytes(font, cff + fdArray,
					{ 0, 1, 1, 1, 8, 0xAD, 29, byteOf(privateDict, 24), byteOf(privateDict, 16), byteOf(privateDict, 8), byteOf(privateDict, 0), 18 });
				// Format 3: one range (first glyph 0, font dictionary 0), then the sentinel.
				WriteFontBytes(font, cff + fdSelect, { 3, 0, 1, 0, 0, 0, byteOf(coveredGlyphs, 8), byteOf(coveredGlyphs, 0) });
				return font;
			};
			Test::AssetTestFixture fixture;
			Json settings = Json::object();
			settings["PixelSize"] = 48.0;
			settings["Spread"] = 8.0;

			// Without the CID keys, the Top DICT's local subroutine draws 'A' as the square, narrower than Inter's 'A'.
			REQUIRE(FontImporter::ValidateSource(square).has_value());
			const Result<ImportResult> plain = ImportFontBytes(fixture, "Square.otf", square, settings);
			REQUIRE_MESSAGE(plain.has_value(), plain.error().ToString());
			const AssetRef<FontData> plainFont = LoadFont(*plain);
			const Result<ImportResult> inter = ImportFontBytes(fixture, "Inter-Regular.otf", original, settings);
			REQUIRE_MESSAGE(inter.has_value(), inter.error().ToString());
			const AssetRef<FontData> interFont = LoadFont(*inter);
			const FontGlyph* squareLetter = FindGlyph(*plainFont, 'A');
			const FontGlyph* interLetter = FindGlyph(*interFont, 'A');
			REQUIRE(squareLetter != nullptr);
			REQUIRE(interLetter != nullptr);
			CHECK(squareLetter->PlaneMax.x - squareLetter->PlaneMin.x < interLetter->PlaneMax.x - interLetter->PlaneMin.x);

			// Every glyph in the FDSelect's range: the CID-keyed font imports, glyph 2 reading the same local subroutine through
			// its font dictionary, so the atlas is the plain font's.
			const Buffer covered = makeCid(glyphCount);
			REQUIRE(FontImporter::ValidateSource(covered).has_value());
			const Result<ImportResult> cid = ImportFontBytes(fixture, "Cid.otf", covered, settings);
			REQUIRE_MESSAGE(cid.has_value(), cid.error().ToString());
			CHECK(LoadFont(*cid)->AtlasPixels == plainFont->AtlasPixels);

			// Only glyphs 0 and 1 in the range: glyph 2's local subroutine call is refused, by validation and so by the import,
			// before stb_truetype reads it (REQUIRE: the import would assert otherwise).
			const Buffer uncovered = makeCid(2);
			const Status validated = FontImporter::ValidateSource(uncovered);
			REQUIRE_FALSE(validated.has_value());
			CHECK(validated.error().GetCode() == ErrorCode::ImportFailed);
			CHECK_MESSAGE(validated.error().GetMessageText().contains("glyph 2 no font dictionary"), validated.error().ToString());
			const Result<ImportResult> imported = ImportFontBytes(fixture, "Uncovered.otf", uncovered, settings);
			REQUIRE_FALSE(imported.has_value());
			CHECK(imported.error().GetMessageText().contains("glyph 2 no font dictionary"));
		}

		TEST_CASE("FontImporter: settings change the atlas resolution and spread")
		{
			Test::AssetTestFixture fixture;
			Json small = Json::object();
			small["PixelSize"] = 16.0;
			small["Spread"] = 2.0;
			Result<ImportResult> imported = ImportFont(fixture, "Small.ttf", ReadInter(), small);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported);
			CHECK(font->PixelSize == 16.0f);
			CHECK(font->Spread == 2.0f);

			Result<ImportResult> defaults = ImportInter(fixture);
			REQUIRE(defaults.has_value());
			const AssetRef<FontData> large = LoadFont(*defaults);
			CHECK(font->AtlasWidth < large->AtlasWidth);
			// Metrics in em units do not depend on the resolution.
			CHECK(font->Ascent == large->Ascent);
			CHECK(FindGlyph(*font, 'W')->Advance == FindGlyph(*large, 'W')->Advance);

			Json invalid = Json::object();
			invalid["PixelSize"] = 4.0;
			Result<ImportResult> rejected = ImportFont(fixture, "Tiny.ttf", ReadInter(), invalid);
			REQUIRE_FALSE(rejected.has_value());
			CHECK(rejected.error().GetCode() == ErrorCode::Validation);
		}

		// M22 (C22.1, R-UI-TEXT's character ranges; Docs/Decisions/0033-m22-contract.md decision 6; stream B): a font's import
		// settings add per-font ranges to ASCII and Latin-1 (FontImportSettings.Ranges, FontImporter version 4).
		TEST_CASE("FontImporter: a font's Ranges add their codepoints to ASCII and Latin-1")
		{
			// Version 4 added Ranges; later versions keep them (version 5, C22.3, adds the glyphs shaping reaches).
			CHECK(FontImporter::Version >= 4);
			Test::AssetTestFixture fixture;
			Result<ImportResult> defaults = ImportInter(fixture);
			REQUIRE(defaults.has_value());
			CHECK(FindGlyph(*LoadFont(*defaults), 0x03A9) == nullptr);

			// Greek capitals (U+0391 to U+03A9): Inter has them; the codepoints the font lacks in a range (U+03A2) are left out.
			Json greek = Json::object();
			greek["Ranges"] = Json::array({ Json{ { "First", 0x0391 }, { "Last", 0x03A9 } } });
			Result<ImportResult> imported = ImportFont(fixture, "Greek.ttf", ReadInter(), greek);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported);
			CHECK(FindGlyph(*font, 0x0391) != nullptr);
			CHECK(FindGlyph(*font, 0x03A9) != nullptr);
			CHECK(FindGlyph(*font, 0x03A2) == nullptr);
			CHECK(FindGlyph(*font, 'A') != nullptr);
			CHECK(FindGlyph(*font, 0x00E9) != nullptr);

			// A range that is reversed, below U+0020 or beyond U+10FFFF is refused.
			for (const Json& range : { Json{ { "First", 0x03A9 }, { "Last", 0x0391 } }, Json{ { "First", 0x0000 }, { "Last", 0x0010 } },
					 Json{ { "First", 0x10FFF0 }, { "Last", 0x110000 } } })
			{
				CAPTURE(range.dump());
				Json invalid = Json::object();
				invalid["Ranges"] = Json::array({ range });
				Result<ImportResult> rejected = ImportFont(fixture, "Bad.ttf", ReadInter(), invalid);
				REQUIRE_FALSE(rejected.has_value());
				CHECK(rejected.error().GetCode() == ErrorCode::Validation);
			}

			// The limits that bound the baker's work: at most 64 ranges and 65,536 codepoints in all, located under /Ranges.
			// The ranges lie in Supplementary Private Use Area-B (U+100000 to U+10FFFF), which Inter lacks, so the accepted
			// import bakes ASCII and Latin-1 only.
			Json many = Json::array();
			for (uint32_t index = 0; index < 65; ++index)
				many.push_back(Json{ { "First", 0x100000 + index }, { "Last", 0x100000 + index } });
			const Json overLimit = Json::array({ Json{ { "First", 0x0FFFFF }, { "Last", 0x10FFFF } } }); // 65,537 codepoints
			for (const Json& ranges : { many, overLimit })
			{
				CAPTURE(ranges.size());
				Json invalid = Json::object();
				invalid["Ranges"] = ranges;
				Result<ImportResult> rejected = ImportFont(fixture, "Large.ttf", ReadInter(), invalid);
				REQUIRE_FALSE(rejected.has_value());
				CHECK(rejected.error().GetCode() == ErrorCode::Validation);
				REQUIRE_FALSE(rejected.error().GetIssues().empty());
				CHECK(rejected.error().GetIssues().front().JsonPointer.starts_with("/Ranges"));
			}
			// Exactly 65,536 codepoints, split over two ranges, is accepted.
			Json atLimit = Json::object();
			atLimit["Ranges"] = Json::array({ Json{ { "First", 0x100000 }, { "Last", 0x107FFF } }, Json{ { "First", 0x108000 }, { "Last", 0x10FFFF } } });
			Result<ImportResult> accepted = ImportFont(fixture, "Limit.ttf", ReadInter(), atLimit);
			REQUIRE_MESSAGE(accepted.has_value(), accepted.error().ToString());
			CHECK(FindGlyph(*LoadFont(*accepted), 'A') != nullptr);
		}

		// The W22.1 review (Docs/Decisions/0033-m22-contract.md): the limits on Ranges bound the codepoints, not each glyph's
		// field, which PixelSize and Spread size, so a large range at the largest settings needs more atlas than
		// MaxFontAtlasSize gives. The bake measures and packs every glyph's box before it rasterizes any field, so such a
		// font fails without computing a field (FontBakeReport::RasterizedGlyphs), where it rasterized all of them first,
		// gigabytes for a CJK font, before learning that they do not fit.
		TEST_CASE("FontImporter: Ranges whose glyphs cannot fit the atlas fail before any glyph is rasterized")
		{
			// At 128 pixels per em with a 32-pixel spread, each A of MakeManyToOneFont is a 137 x 154 pixel field: the first
			// 16,384 codepoints of CJK Unified Ideographs (U+4E00 to U+8DFF) need more pixels than a 16384 x 16384 atlas has.
			const Buffer font = MakeManyToOneFont(0x4E00, 0x9FFF);
			FontImportSettings settings{ .PixelSize = 128.0f, .Spread = 32.0f, .Ranges = { FontCharacterRange{ .First = 0x4E00, .Last = 0x8DFF } } };
			FontBakeReport report;
			const Result<FontData> refused = FontImporter::Bake(font, settings, "Assets/Fonts/Cjk.ttf", report);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::ImportFailed);
			CHECK(report.Glyphs == 2 + 16384); // the space, O and the range
			CHECK(report.AtlasSize == 0);
			REQUIRE(report.RasterizedGlyphs == 0);

			// The import reads its settings and bakes the same way: ImportFailed, naming the source.
			Test::AssetTestFixture fixture;
			Json json = Json::object();
			json["PixelSize"] = 128.0;
			json["Spread"] = 32.0;
			json["Ranges"] = Json::array({ Json{ { "First", 0x4E00 }, { "Last", 0x8DFF } } });
			const Result<ImportResult> imported = ImportFontBytes(fixture, "Cjk.ttf", font, json);
			REQUIRE_FALSE(imported.has_value());
			CHECK(imported.error().GetCode() == ErrorCode::ImportFailed);
			CHECK(imported.error().ToString().contains("Cjk.ttf"));

			// A range that fits rasterizes each glyph with an outline once, O and the range's 64 codepoints (the space has no
			// field), into the smallest atlas that holds them.
			settings.Ranges = { FontCharacterRange{ .First = 0x4E00, .Last = 0x4E3F } };
			const Result<FontData> baked = FontImporter::Bake(font, settings, "Assets/Fonts/Cjk.ttf", report);
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			CHECK(report.Glyphs == 2 + 64);
			CHECK(report.RasterizedGlyphs == 1 + 64);
			CHECK(report.AtlasSize == 2048);
			CHECK(baked->AtlasWidth == report.AtlasSize);
			CHECK(baked->Glyphs.size() == report.Glyphs);
			const FontGlyph* first = FindGlyph(*baked, 0x4E00);
			const FontGlyph* last = FindGlyph(*baked, 0x4E3F);
			REQUIRE(first != nullptr);
			REQUIRE(last != nullptr);
			CHECK(first->PlaneMax - first->PlaneMin == last->PlaneMax - last->PlaneMin);
			CHECK(FindGlyph(*baked, 0x4E40) == nullptr);
		}

		// FontImporter.h's version 4 rules beside the contract's case: a codepoint named twice is baked once, so ranges
		// within ASCII and Latin-1 change nothing; a range's glyphs are not kerned; a reversed range is located at its element.
		TEST_CASE("FontImporter: overlapping Ranges bake each codepoint once, and only ASCII and Latin-1 glyphs are kerned")
		{
			Test::AssetTestFixture fixture;
			Result<ImportResult> defaults = ImportInter(fixture);
			REQUIRE_MESSAGE(defaults.has_value(), defaults.error().ToString());

			// Ranges inside ASCII and Latin-1, overlapping each other, and an explicit empty list cook the defaults' bytes.
			Json overlapping = Json::object();
			overlapping["PixelSize"] = 48.0;
			overlapping["Spread"] = 8.0;
			overlapping["Ranges"] = Json::array({ Json{ { "First", 0x41 }, { "Last", 0x5A } }, Json{ { "First", 0x50 }, { "Last", 0xFF } } });
			Json empty = overlapping;
			empty["Ranges"] = Json::array();
			for (const Json& settings : { overlapping, empty })
			{
				CAPTURE(settings.dump());
				Result<ImportResult> imported = ImportFont(fixture, "Same.ttf", ReadInter(), settings);
				REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
				CHECK(imported->Artifacts.front().Cooked == defaults->Artifacts.front().Cooked);
			}

			// Greek capitals and small letters: their glyphs join the atlas, and the kerning stays the defaults' pairs.
			Json greek = overlapping;
			greek["Ranges"] = Json::array({ Json{ { "First", 0x0391 }, { "Last", 0x03C9 } } });
			Result<ImportResult> imported = ImportFont(fixture, "Greek.ttf", ReadInter(), greek);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported);
			const AssetRef<FontData> latin = LoadFont(*defaults);
			CHECK(FindGlyph(*font, 0x03B1) != nullptr);
			CHECK(font->Glyphs.size() > latin->Glyphs.size());
			CHECK(font->Kerning == latin->Kerning);
			CHECK(std::ranges::is_sorted(font->Glyphs, {}, &FontGlyph::Codepoint));

			// A reversed range is located at its Last.
			Json reversed = Json::object();
			reversed["Ranges"] = Json::array({ Json{ { "First", 0x41 }, { "Last", 0x5A } }, Json{ { "First", 0x03A9 }, { "Last", 0x0391 } } });
			Result<ImportResult> rejected = ImportFont(fixture, "Reversed.ttf", ReadInter(), reversed);
			REQUIRE_FALSE(rejected.has_value());
			CHECK(rejected.error().GetCode() == ErrorCode::Validation);
			REQUIRE_FALSE(rejected.error().GetIssues().empty());
			CHECK(rejected.error().GetIssues().front().JsonPointer == "/Ranges/1/Last");
		}

		TEST_CASE("FontImporter: the generated Glyphs.ttf imports its quadratic outlines, counters and legacy kerning")
		{
			// Tests/Data/Assets/Fonts/Glyphs.ttf (MakeFormatFixtures.py): 1000 units per em, ascent 800, descent -200; space
			// (advance 250, no outline), A and V (advance 600, straight contours, A with a counter), O (advance 600, quadratic
			// curves around a counter); its kern table (format 0) kerns A-V by -80 and V-A by -60 units.
			Test::AssetTestFixture fixture;
			Json settings = Json::object();
			settings["PixelSize"] = 48.0;
			settings["Spread"] = 8.0;
			Result<ImportResult> imported = ImportFont(fixture, "Glyphs.ttf", ReadFontFixture("Glyphs.ttf"), settings);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported);
			CHECK(font->Ascent == doctest::Approx(0.8f));
			CHECK(font->Descent == doctest::Approx(-0.2f));
			CHECK(font->LineGap == 0.0f);
			REQUIRE(font->Glyphs.size() == 4);
			CHECK(FindGlyph(*font, 'B') == nullptr);
			const FontGlyph* space = FindGlyph(*font, ' ');
			REQUIRE(space != nullptr);
			CHECK(space->Advance == doctest::Approx(0.25f));
			CHECK(space->PlaneMin == space->PlaneMax);
			for (const uint32_t codepoint : { uint32_t{ 'A' }, uint32_t{ 'O' }, uint32_t{ 'V' } })
			{
				CAPTURE(codepoint);
				const FontGlyph* glyph = FindGlyph(*font, codepoint);
				REQUIRE(glyph != nullptr);
				CHECK(glyph->Advance == doctest::Approx(0.6f));
				// The outlines span about 0 to 0.7 em in height and 0.5 em or more in width, plus the padding.
				CHECK(glyph->PlaneMax.y - glyph->PlaneMin.y > 0.7f);
				CHECK(glyph->PlaneMax.x - glyph->PlaneMin.x > 0.5f);
			}
			// Inside-positive: the middle of O's ring (x 100 of 50..150, y 350) is inside, its counter's centre outside.
			const FontGlyph* letter = FindGlyph(*font, 'O');
			REQUIRE(letter != nullptr);
			const auto atlasAt = [&font, letter](float emX, float emY)
			{
				const glm::vec2 plane(emX, emY);
				const glm::vec2 t = (plane - letter->PlaneMin) / (letter->PlaneMax - letter->PlaneMin);
				// Plane y grows up, atlas y down.
				return SampleAtlas(*font, glm::vec2(letter->AtlasMin.x + t.x * (letter->AtlasMax.x - letter->AtlasMin.x), letter->AtlasMax.y - t.y * (letter->AtlasMax.y - letter->AtlasMin.y)));
			};
			CHECK(atlasAt(0.1f, 0.35f) > 128);
			CHECK(atlasAt(0.3f, 0.35f) < 128);
			CHECK(GetKerning(*font, 'A', 'V') == doctest::Approx(-0.08f));
			CHECK(GetKerning(*font, 'V', 'A') == doctest::Approx(-0.06f));
			CHECK(GetKerning(*font, 'A', 'O') == 0.0f);
			CHECK(font->Kerning.size() == 2);
		}

		TEST_CASE("FontImporter: the pinned Inter OTF imports through its CFF outlines")
		{
			// Tests/Data/Assets/Fonts/Inter-Regular.otf (FetchAssets.py fixture): the same Inter 4.1 design as the engine's
			// TrueType font, with CFF outlines ('OTTO'), so the metrics, character set and kerning agree with it.
			Test::AssetTestFixture fixture;
			Json settings = Json::object();
			settings["PixelSize"] = 48.0;
			settings["Spread"] = 8.0;
			const Buffer otf = ReadFontFixture("Inter-Regular.otf");
			REQUIRE(otf.size() > 4);
			CHECK(std::to_integer<char>(otf[0]) == 'O');
			CHECK(std::to_integer<char>(otf[1]) == 'T');
			CHECK(std::to_integer<char>(otf[2]) == 'T');
			CHECK(std::to_integer<char>(otf[3]) == 'O');
			Result<ImportResult> imported = ImportFont(fixture, "Inter-Regular.otf", otf, settings);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported);
			Result<ImportResult> truetype = ImportInter(fixture);
			REQUIRE(truetype.has_value());
			const AssetRef<FontData> reference = LoadFont(*truetype);
			CHECK(font->Glyphs.size() == reference->Glyphs.size());
			CHECK(font->Ascent == doctest::Approx(reference->Ascent));
			CHECK(font->Descent == doctest::Approx(reference->Descent));
			for (uint32_t codepoint = 0x20; codepoint <= 0x7E; ++codepoint)
			{
				CAPTURE(codepoint);
				const FontGlyph* glyph = FindGlyph(*font, codepoint);
				REQUIRE(glyph != nullptr);
				CHECK(glyph->Advance == doctest::Approx(FindGlyph(*reference, codepoint)->Advance));
			}
			CHECK(GetKerning(*font, 'A', 'V') < 0.0f);
			CHECK(GetKerning(*font, 'A', 'V') == doctest::Approx(GetKerning(*reference, 'A', 'V')));
			// The CFF outline rasterizes inside-positive like the TrueType one: the stem of 'H' is inside.
			const FontGlyph* letter = FindGlyph(*font, 'H');
			REQUIRE(letter != nullptr);
			const glm::vec2 stem(letter->AtlasMin.x + 10.0f / static_cast<float>(font->AtlasWidth), (letter->AtlasMin.y + letter->AtlasMax.y) * 0.5f);
			CHECK(SampleAtlas(*font, stem) > 128);
		}

		// ADR 0022 "Integration": stb_truetype's distance-field solver skips cubic segments, which only CFF outlines have, so
		// every curved .otf glyph used to import garbled ('Inter OTF' rendered as 'Int_r TF'). The rasterizer now replaces
		// cubics by quadratics before the solver, so the CFF and the TrueType outlines of the same design give nearly the
		// same field: compared at the same em-space points, they differ by a few levels at most (the TrueType outlines are
		// themselves a quadratic approximation of the cubic masters), where a dropped segment moves the field by its whole
		// range.
		TEST_CASE("FontImporter: the OTF's cubic outlines rasterize like the TrueType outlines of the same design")
		{
			Test::AssetTestFixture fixture;
			Json settings = Json::object();
			settings["PixelSize"] = 48.0;
			settings["Spread"] = 8.0;
			Result<ImportResult> imported = ImportFont(fixture, "Inter-Regular.otf", ReadFontFixture("Inter-Regular.otf"), settings);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported);
			Result<ImportResult> truetype = ImportInter(fixture);
			REQUIRE(truetype.has_value());
			const AssetRef<FontData> reference = LoadFont(*truetype);
			constexpr int Samples = 24;
			float worst = 0.0f;
			double total = 0.0;
			uint32_t count = 0;
			for (uint32_t codepoint = 0x21; codepoint <= 0x7E; ++codepoint)
			{
				CAPTURE(codepoint);
				const FontGlyph* glyph = FindGlyph(*font, codepoint);
				const FontGlyph* expected = FindGlyph(*reference, codepoint);
				REQUIRE(glyph != nullptr);
				REQUIRE(expected != nullptr);
				// The same outline, so the same box within a pixel (1/48 em).
				CHECK(glm::all(glm::lessThanEqual(glm::abs(glyph->PlaneMin - expected->PlaneMin), glm::vec2(1.0f / 48.0f + 1e-4f))));
				CHECK(glm::all(glm::lessThanEqual(glm::abs(glyph->PlaneMax - expected->PlaneMax), glm::vec2(1.0f / 48.0f + 1e-4f))));
				const glm::vec2 low = glm::max(glyph->PlaneMin, expected->PlaneMin);
				const glm::vec2 high = glm::min(glyph->PlaneMax, expected->PlaneMax);
				float glyphWorst = 0.0f;
				for (int row = 0; row < Samples; ++row)
				{
					for (int column = 0; column < Samples; ++column)
					{
						const glm::vec2 t((static_cast<float>(column) + 0.5f) / Samples, (static_cast<float>(row) + 0.5f) / Samples);
						const glm::vec2 plane = low + t * (high - low);
						const float difference = std::abs(SampleGlyph(*font, *glyph, plane) - SampleGlyph(*reference, *expected, plane));
						glyphWorst = std::max(glyphWorst, difference);
						total += difference;
						++count;
					}
				}
				// Measured: at most one level (rounding and interpolation) for every printable ASCII glyph.
				CHECK(glyphWorst <= 4.0f);
				worst = std::max(worst, glyphWorst);
			}
			CAPTURE(worst);
			CHECK(total / count < 0.25);
			// 'O' as the report that found the defect described it: across its middle row the field rises above the edge
			// value in the left half of the ring and falls below it in the counter.
			const FontGlyph* letter = FindGlyph(*font, 'O');
			REQUIRE(letter != nullptr);
			const float middle = (letter->PlaneMin.y + letter->PlaneMax.y) * 0.5f;
			const float centre = (letter->PlaneMin.x + letter->PlaneMax.x) * 0.5f;
			float ring = 0.0f;
			for (int step = 0; step <= Samples; ++step)
				ring = std::max(ring, SampleGlyph(*font, *letter, glm::vec2(letter->PlaneMin.x + (centre - letter->PlaneMin.x) * static_cast<float>(step) / Samples, middle)));
			CHECK(ring > 128.0f);
			CHECK(SampleGlyph(*font, *letter, glm::vec2(centre, middle)) < 128.0f);
		}

		// Docs/Decisions/0030-m19-contract.md decision 23 (A-STBTT): version 3 rasterizes through stb_truetype.h of the
		// vendored stb (Vendor/stb, commit 2c980bb) instead of Dear ImGui's imstb_truetype.h, and keeps version 2's distance
		// fields: every codepoint glyph of the Inter TrueType and CFF fonts at the default settings has the field it had,
		// wherever the atlas packs it (HashGlyphFields). Every later version keeps them, so the case checks no version
		// number: version 4 (M22, Docs/Decisions/0033-m22-contract.md decision 6) kept a font without Ranges byte for byte,
		// and version 5 (C22.3, decision 44) adds the glyphs shaping reaches to the atlas, which "FontImporter: version 5
		// bakes the glyphs shaping reaches, their indices and the font's shaping subset" checks. This case compared the whole
		// atlases until the review of C22.3, which recorded their fields instead.
		TEST_CASE("FontImporter: version 3 rasterizes through the vendored stb_truetype.h with the glyph fields of version 2")
		{
			Test::AssetTestFixture fixture;
			Json settings = Json::object();
			settings["PixelSize"] = 48.0;
			settings["Spread"] = 8.0;
			Result<ImportResult> truetype = ImportInter(fixture);
			REQUIRE_MESSAGE(truetype.has_value(), truetype.error().ToString());
			CHECK(HashGlyphFields(*LoadFont(*truetype)) == InterTrueTypeFieldsHash);
			Result<ImportResult> cff = ImportFont(fixture, "Inter-Regular.otf", ReadFontFixture("Inter-Regular.otf"), settings);
			REQUIRE_MESSAGE(cff.has_value(), cff.error().ToString());
			CHECK(HashGlyphFields(*LoadFont(*cff)) == InterCffFieldsHash);
		}

		// C22.3 (Docs/Decisions/0033-m22-contract.md decision 44; stream S): version 5 on the committed Inter and the generated
		// Glyphs.ttf, which need no fixture of stream F: the glyphs only shaping reaches are packed after the codepoint glyphs,
		// every baked glyph is indexed once with its codepoint glyph's fields, the font's subset is embedded, and Inter's
		// atlas is the one stream S recorded.
		TEST_CASE("FontImporter: version 5 indexes every baked glyph once, packs the shaping glyphs after the codepoint glyphs and embeds their subset")
		{
			const Buffer inter = ReadInter();
			FontBakeReport report;
			const Result<FontData> font = FontImporter::Bake(inter, {}, "Inter-Regular.ttf", report);
			REQUIRE_MESSAGE(font.has_value(), font.error().ToString());
			CHECK(report.ShapingGlyphs > 0u);
			CHECK(report.Glyphs == font->Glyphs.size() + report.ShapingGlyphs);
			CHECK(std::ranges::count_if(font->IndexedGlyphs, [](const FontGlyph& glyph)
			{
				return glyph.Codepoint == 0;
			}) == static_cast<std::ptrdiff_t>(report.ShapingGlyphs));
			// Each codepoint glyph is indexed with its fields, under the smallest codepoint that maps to its glyph.
			for (const FontGlyph& glyph : font->Glyphs)
			{
				CAPTURE(glyph.Codepoint);
				const FontGlyph* indexed = FindGlyphByIndex(*font, glyph.GlyphIndex);
				REQUIRE(indexed != nullptr);
				CHECK(indexed->Advance == glyph.Advance);
				CHECK(indexed->PlaneMin == glyph.PlaneMin);
				CHECK(indexed->Codepoint <= glyph.Codepoint);
				CHECK(indexed->Codepoint != 0u);
			}
			// The shelf packer places the shaping glyphs after every codepoint glyph: further down, or further right on the
			// last codepoint glyph's shelf.
			const auto packedAt = [](const FontGlyph& glyph)
			{
				return std::pair(glyph.AtlasMin.y, glyph.AtlasMin.x);
			};
			std::pair<float, float> lastCodepointGlyph(0.0f, 0.0f);
			for (const FontGlyph& glyph : font->Glyphs)
			{
				if (glyph.AtlasMin != glyph.AtlasMax)
					lastCodepointGlyph = std::max(lastCodepointGlyph, packedAt(glyph));
			}
			for (const FontGlyph& glyph : font->IndexedGlyphs)
			{
				if (glyph.Codepoint == 0 && glyph.AtlasMin != glyph.AtlasMax)
					CHECK(packedAt(glyph) > lastCodepointGlyph);
			}
			CHECK(font->UnitsPerEm >= MinFontUnitsPerEm);
			CHECK_FALSE(font->ShapingSource.empty());
			CHECK(font->ShapingSource.size() < inter.size());
			// Inter's codepoint glyphs keep their fields, and its atlas is the one recorded for version 5.
			CHECK(HashGlyphFields(*font) == InterTrueTypeFieldsHash);
			CHECK(XXH64(font->AtlasPixels) == InterTrueTypeShapingAtlasHash);

			// Glyphs.ttf substitutes nothing: no shaping glyph, one indexed glyph per codepoint glyph.
			const Result<FontData> glyphs = FontImporter::Bake(ReadFontFixture("Glyphs.ttf"), {}, "Glyphs.ttf", report);
			REQUIRE_MESSAGE(glyphs.has_value(), glyphs.error().ToString());
			CHECK(report.ShapingGlyphs == 0u);
			CHECK(glyphs->IndexedGlyphs.size() == glyphs->Glyphs.size());
			CHECK(glyphs->UnitsPerEm == 1000u);
		}

		// C22.3 (Docs/Decisions/0033-m22-contract.md decision 44; stream S): version 5's shaping data. The Noto Sans Arabic
		// fixture is stream F's (pinned in decision 42), so the case runs once both streams have landed.
		TEST_CASE("FontImporter: version 5 bakes the glyphs shaping reaches, their indices and the font's shaping subset")
		{
			Test::AssetTestFixture fixture;
			// The Arabic letters Beh, Alef, Beh and Teh Marbuta (U+0628, U+0627, U+062A, U+0629) and the space.
			Json settings = Json::object();
			settings["Ranges"] = Json::array({ Json{ { "First", 0x0627 }, { "Last", 0x062A } } });
			const Result<ImportResult> imported = ImportFont(fixture, "NotoSansArabic-Regular.ttf", ReadFontFixture("NotoSansArabic-Regular.ttf"), settings);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported);
			// M53 moved the version to 6 (StringTables, Locales and Characters), baking version 5's payloads for unchanged
			// settings ("FontImporter: unchanged settings bake version 5's payload byte for byte").
			CHECK(FontImporter::Version == 6u);
			CHECK(font->UnitsPerEm == 1000u);
			CHECK_FALSE(font->ShapingSource.empty());
			// Every codepoint glyph is indexed with its own glyph index, and shaping adds Beh's initial and medial forms, which
			// no codepoint maps to.
			REQUIRE(FindGlyph(*font, 0x0628) != nullptr);
			const FontGlyph* beh = FindGlyphByIndex(*font, FindGlyph(*font, 0x0628)->GlyphIndex);
			REQUIRE(beh != nullptr);
			CHECK(beh->Codepoint == 0x0628u);
			CHECK(beh->AtlasMin == FindGlyph(*font, 0x0628)->AtlasMin);
			const auto shapingOnly = std::ranges::count_if(font->IndexedGlyphs, [](const FontGlyph& glyph)
			{
				return glyph.Codepoint == 0;
			});
			CHECK(shapingOnly >= 2);
			CHECK(std::ranges::is_sorted(font->IndexedGlyphs, {}, &FontGlyph::GlyphIndex));
			// The subset keeps what HarfBuzz shapes with and is far smaller than the font.
			CHECK(font->ShapingSource.size() < ReadFontFixture("NotoSansArabic-Regular.ttf").size() / 2);

			// The bake is deterministic. Inter at the default settings, the built-in default font, gains the glyphs its
			// default features reach from ASCII and Latin-1 (contextual alternates among them), so its atlas changes
			// deliberately (the lead's decision 2 of the review of C22.3: the Text, Ui and UiWidgets goldens that move are
			// regenerated at W22.3's integration); its codepoint glyphs keep their fields.
			const Result<ImportResult> again = ImportFont(fixture, "NotoSansArabic-Regular.ttf", ReadFontFixture("NotoSansArabic-Regular.ttf"), settings);
			REQUIRE(again.has_value());
			CHECK(again->Artifacts.front().Cooked == imported->Artifacts.front().Cooked);
			const Result<ImportResult> inter = ImportInter(fixture);
			REQUIRE(inter.has_value());
			const AssetRef<FontData> interFont = LoadFont(*inter);
			CHECK(std::ranges::count_if(interFont->IndexedGlyphs, [](const FontGlyph& glyph)
			{
				return glyph.Codepoint == 0;
			}) > 0);
			CHECK(HashGlyphFields(*interFont) == InterTrueTypeFieldsHash);
			CHECK(XXH64(interFont->AtlasPixels) == InterTrueTypeShapingAtlasHash);
		}

		// M53 (Docs/Decisions/0072-m53-fonts-from-text.md decisions 3D to 3F; Roadmap M53's acceptance): fonts from string
		// tables, on the Japanese fixture and the Dialogue table ("こんにちは！" in ja, Hud.Score's fallback "Score:\t{score}").
		TEST_CASE("FontImporter: a font bakes the characters its string tables return in the chosen locales")
		{
			Test::AssetTestFixture fixture;
			const Buffer japanese = ReadFontFixture("NotoSansJP-Regular.otf");
			const std::vector<uint32_t> greeting = { 0x3053, 0x3061, 0x306B, 0x306F, 0x3093, 0xFF01 }; // こちにはん！, sorted
			Json settings = Json::object();
			settings["StringTables"] = Json::array({ std::format("{}", DialogueTableHandle) });
			settings["Locales"] = Json::array({ "JA" }); // a tag matches ignoring ASCII case
			const TableImport ja = ImportWithDialogue(fixture, "NotoSansJP-Regular.otf", japanese, settings);
			REQUIRE_MESSAGE(ja.Imported.has_value(), ja.Imported.error().ToString());
			const AssetRef<FontData> jaFont = LoadFont(*ja.Imported);
			CHECK(GetBakedCodepointsBeyondLatin1(*jaFont) == greeting);
			// ASCII and Latin-1 stay: the fallback's Latin text, and every other character of the base set.
			CHECK(FindGlyph(*jaFont, 'S') != nullptr);
			CHECK(FindGlyph(*jaFont, 0xE9) != nullptr);
			CHECK(FindGlyph(*jaFont, 0x65E5) == nullptr); // 日, which no string holds

			// German alone gathers nothing beyond Latin-1; every locale gathers the Japanese too.
			settings["Locales"] = Json::array({ "de" });
			const TableImport de = ImportWithDialogue(fixture, "NotoSansJP-Regular.otf", japanese, settings);
			REQUIRE_MESSAGE(de.Imported.has_value(), de.Imported.error().ToString());
			CHECK(GetBakedCodepointsBeyondLatin1(*LoadFont(*de.Imported)).empty());
			settings.erase("Locales");
			const TableImport all = ImportWithDialogue(fixture, "NotoSansJP-Regular.otf", japanese, settings);
			REQUIRE_MESSAGE(all.Imported.has_value(), all.Imported.error().ToString());
			CHECK(GetBakedCodepointsBeyondLatin1(*LoadFont(*all.Imported)) == greeting);

			// An entry without a value in the chosen locale bakes its fallback's (the table's first locale): in de, "Only.Ja"
			// reads 日本, the string Loc.Get returns there.
			const std::array<ProjectStringTable, 1> onlyJa = { ProjectStringTable{ .Handle = MenuTableHandle, .Path = "Assets/Text/OnlyJa.stringtable" } };
			const std::array<std::string, 1> onlyJaText = {
				R"({"Format": "StringTable", "Version": 1, "Locales": ["ja", "de"], "Entries": [{"Key": "Only.Ja", "Values": {"ja": "\u65e5\u672c"}}]})"
			};
			Json german = Json::object();
			german["StringTables"] = Json::array({ std::format("{}", MenuTableHandle) });
			german["Locales"] = Json::array({ "de" });
			const TableImport fallback = ImportFontWithTables(fixture, "NotoSansJP-Regular.otf", japanese, german, onlyJa, onlyJaText);
			REQUIRE_MESSAGE(fallback.Imported.has_value(), fallback.Imported.error().ToString());
			CHECK(GetBakedCodepointsBeyondLatin1(*LoadFont(*fallback.Imported)) == std::vector<uint32_t>{ 0x65E5, 0x672C });
		}

		TEST_CASE("FontImporter: Characters, Ranges and the tables' characters bake as one sorted set, each codepoint once")
		{
			Test::AssetTestFixture fixture;
			const Buffer japanese = ReadFontFixture("NotoSansJP-Regular.otf");
			// こ and ん in all three, 日 and 本 in Characters only, ぁ in Ranges only, ！ from the table alone; a control in
			// Characters bakes nothing.
			Json settings = Json::object();
			settings["StringTables"] = Json::array({ std::format("{}", DialogueTableHandle) });
			settings["Locales"] = Json::array({ "ja" });
			settings["Characters"] = "\xE6\x9C\xAC\xE3\x81\x93\t\xE6\x97\xA5\xE3\x82\x93\xE3\x81\x93";
			settings["Ranges"] = Json::array({ Json{ { "First", 0x3093 }, { "Last", 0x3093 } }, Json{ { "First", 0x3041 }, { "Last", 0x3041 } },
				Json{ { "First", 0x3053 }, { "Last", 0x3053 } } });
			const TableImport imported = ImportWithDialogue(fixture, "NotoSansJP-Regular.otf", japanese, settings);
			REQUIRE_MESSAGE(imported.Imported.has_value(), imported.Imported.error().ToString());
			const AssetRef<FontData> font = LoadFont(*imported.Imported);
			CHECK(GetBakedCodepointsBeyondLatin1(*font) == std::vector<uint32_t>{ 0x3041, 0x3053, 0x3061, 0x306B, 0x306F, 0x3093, 0x65E5, 0x672C, 0xFF01 });
			CHECK(std::ranges::is_sorted(font->Glyphs, {}, &FontGlyph::Codepoint));
			CHECK(std::ranges::adjacent_find(font->Glyphs, {}, &FontGlyph::Codepoint) == font->Glyphs.end());

			// Order-free: the same characters in another order, and Ranges reordered, bake the same bytes.
			Json reordered = settings;
			reordered["Characters"] = "\xE3\x82\x93\xE6\x97\xA5\xE6\x9C\xAC\xE3\x81\x93";
			reordered["Ranges"] = Json::array({ Json{ { "First", 0x3041 }, { "Last", 0x3041 } } });
			const TableImport again = ImportWithDialogue(fixture, "NotoSansJP-Regular.otf", japanese, reordered);
			REQUIRE_MESSAGE(again.Imported.has_value(), again.Imported.error().ToString());
			CHECK(again.Imported->Artifacts.front().Cooked == imported.Imported->Artifacts.front().Cooked);

			// Controls are left out of Characters and of the tables' strings: with Ranges at the 65,536-codepoint limit beyond
			// ASCII and Latin-1, a C1 control in Characters (U+0085) and a table string holding a line feed and a tab still
			// import (Inter has none of the range's glyphs), where a counted control would exceed the limit.
			const Buffer inter = ReadInter();
			Json atLimit = Json::object();
			atLimit["Ranges"] = Json::array({ Json{ { "First", 0x10000 }, { "Last", 0x1FFFF } } });
			atLimit["Characters"] = "\xC2\x85";
			const Result<ImportResult> withControl = ImportFont(fixture, "Inter-Regular.ttf", inter, atLimit);
			CHECK_MESSAGE(withControl.has_value(), withControl.error().ToString());
			atLimit.erase("Characters");
			atLimit["StringTables"] = Json::array({ std::format("{}", MenuTableHandle) });
			const std::array<ProjectStringTable, 1> controls = { ProjectStringTable{ .Handle = MenuTableHandle, .Path = "Assets/Text/Controls.stringtable" } };
			const std::array<std::string, 1> controlsText = {
				R"({"Format": "StringTable", "Version": 1, "Locales": ["en"], "Entries": [{"Key": "Controls", "Values": {"en": "a\nb\tc"}}]})"
			};
			const TableImport tableControls = ImportFontWithTables(fixture, "Inter-Regular.ttf", inter, atLimit, controls, controlsText);
			CHECK_MESSAGE(tableControls.Imported.has_value(), tableControls.Imported.error().ToString());
		}

		TEST_CASE("FontImporter: a font baked from a string table equals one baked from the same Characters")
		{
			Test::AssetTestFixture fixture;
			const Buffer japanese = ReadFontFixture("NotoSansJP-Regular.otf");
			Json fromTable = Json::object();
			fromTable["StringTables"] = Json::array({ std::format("{}", DialogueTableHandle) });
			fromTable["Locales"] = Json::array({ "ja" });
			const TableImport table = ImportWithDialogue(fixture, "NotoSansJP-Regular.otf", japanese, fromTable);
			REQUIRE_MESSAGE(table.Imported.has_value(), table.Imported.error().ToString());
			// What Loc.Get returns in ja: the greeting, Hud.Score's and Hud.Empty's fallback (en-US) strings.
			Json fromCharacters = Json::object();
			fromCharacters["Characters"] = "\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF\xEF\xBC\x81Score:\t{score}";
			const Result<ImportResult> characters = ImportFont(fixture, "NotoSansJP-Regular.otf", japanese, fromCharacters);
			REQUIRE_MESSAGE(characters.has_value(), characters.error().ToString());
			CHECK(table.Imported->Artifacts.front().Cooked == characters->Artifacts.front().Cooked);
			// The static Bake takes the gathered codepoints as Import does.
			FontImportSettings settings;
			settings.Characters = "Score:{score}";
			const std::array<uint32_t, 6> gathered = { 0x3053, 0x3093, 0x306B, 0x3061, 0x306F, 0xFF01 };
			FontBakeReport report;
			const Result<FontData> baked = FontImporter::Bake(japanese, settings, "NotoSansJP-Regular.otf", report, gathered);
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			CHECK(CookFont(*baked, FontImporter::Version) == characters->Artifacts.front().Cooked);
		}

		TEST_CASE("FontImporter: the import records each table's source as a read and no table as a dependency")
		{
			Test::AssetTestFixture fixture;
			const std::array<ProjectStringTable, 2> tables = {
				ProjectStringTable{ .Handle = DialogueTableHandle, .Path = "Assets/Text/Dialogue.stringtable" },
				ProjectStringTable{ .Handle = MenuTableHandle, .Path = "Assets/Text/Menu.stringtable" },
			};
			const std::string menu = R"({"Format": "StringTable", "Version": 1, "Locales": ["en"], "Entries": [{"Key": "Menu.Start", "Values": {"en": "Start"}}]})";
			const std::array<std::string, 2> texts = { ReadDialogueTable(), menu };
			Json settings = Json::object();
			settings["StringTables"] = Json::array({ std::format("{}", MenuTableHandle), std::format("{}", DialogueTableHandle) });
			settings["Fallbacks"] = Json::array({ std::format("{}", AssetHandle(0x7A9A)) });
			const TableImport imported = ImportFontWithTables(fixture, "Inter-Regular.ttf", ReadInter(), settings, tables, texts);
			REQUIRE_MESSAGE(imported.Imported.has_value(), imported.Imported.error().ToString());
			// Both sources read, each with the XXH64 of its bytes, sorted by path; both handles looked up.
			REQUIRE(imported.Reads.size() == 2);
			CHECK(imported.Reads[0].Path == fixture.ProjectPath("Assets/Text/Dialogue.stringtable"));
			CHECK(imported.Reads[0].Hash == XXH64(texts[0]));
			CHECK(imported.Reads[1].Path == fixture.ProjectPath("Assets/Text/Menu.stringtable"));
			CHECK(imported.Reads[1].Hash == XXH64(texts[1]));
			const auto lookedUp = [&imported](AssetHandle handle)
			{
				return std::ranges::any_of(imported.Lookups, [handle](const ImportAssetLookup& lookup)
				{
					return lookup.RequestedHandle == handle;
				});
			};
			CHECK(lookedUp(DialogueTableHandle));
			CHECK(lookedUp(MenuTableHandle));
			// The cooked font references its fallback alone: no table is a dependency, and no table is a dependency file.
			CHECK(imported.Imported->Dependencies == std::vector<AssetHandle>{ AssetHandle(0x7A9A) });
			const Buffer inter = ReadInter();
			const Result<std::vector<VfsPath>> files = FontImporter().ListDependencyFiles(inter, fixture.ProjectPath("Assets/Fonts/Inter-Regular.ttf"));
			REQUIRE(files.has_value());
			CHECK(files->empty());
		}

		TEST_CASE("FontImporter: a missing table, a locale no table holds, ill-formed Characters or too many codepoints is a located Validation error")
		{
			Test::AssetTestFixture fixture;
			const Buffer inter = ReadInter();
			const auto firstPointer = [](const Result<ImportResult>& result)
			{
				REQUIRE_FALSE(result.has_value());
				CHECK(result.error().GetCode() == ErrorCode::Validation);
				REQUIRE_FALSE(result.error().GetIssues().empty());
				return result.error().GetIssues().front().JsonPointer;
			};
			Json settings = Json::object();
			settings["StringTables"] = Json::array({ std::format("{}", DialogueTableHandle) });

			// A table no asset is, a table that is a script, a table that is another source's dependency file, and a table
			// whose source does not parse (its own error in the message): each under /StringTables/<index>.
			const std::array<ProjectStringTable, 1> none = { ProjectStringTable{ .Handle = MenuTableHandle, .Path = "Assets/Text/Menu.stringtable" } };
			CHECK(firstPointer(ImportFontWithTables(fixture, "Inter-Regular.ttf", inter, settings, none, {}).Imported) == "/StringTables/0");
			const std::array<ProjectStringTable, 1> script = { ProjectStringTable{ .Handle = DialogueTableHandle, .Path = "Assets/Scripts/Probe.luau", .Type = AssetType::Script } };
			const std::array<std::string, 1> scriptText = { "return {}" };
			CHECK(firstPointer(ImportFontWithTables(fixture, "Inter-Regular.ttf", inter, settings, script, scriptText).Imported) == "/StringTables/0");
			const std::array<ProjectStringTable, 1> dependency = { ProjectStringTable{ .Handle = DialogueTableHandle, .Path = "Assets/Text/Data.bin", .Kind = AssetMetaKind::Dependency } };
			CHECK(firstPointer(ImportFontWithTables(fixture, "Inter-Regular.ttf", inter, settings, dependency, {}).Imported) == "/StringTables/0");
			const std::array<ProjectStringTable, 1> broken = { ProjectStringTable{ .Handle = DialogueTableHandle, .Path = "Assets/Text/Dialogue.stringtable" } };
			const std::array<std::string, 1> brokenText = { R"({"Format": "StringTable", "Version": 1, "Locales": ["en"], "Entries": [{"Key": ""}]})" };
			const TableImport unparsed = ImportFontWithTables(fixture, "Inter-Regular.ttf", inter, settings, broken, brokenText);
			CHECK(firstPointer(unparsed.Imported) == "/StringTables/0");
			CHECK(unparsed.Imported.error().ToString().contains("Assets/Text/Dialogue.stringtable"));
			// A registered table whose source cannot be read (its file deleted, its .meta kept): located, the path named.
			const std::array<ProjectStringTable, 1> unread = { ProjectStringTable{ .Handle = MenuTableHandle, .Path = "Assets/Text/Menu.stringtable" } };
			Json namesMenu = Json::object();
			namesMenu["StringTables"] = Json::array({ std::format("{}", MenuTableHandle) });
			const TableImport unreadable = ImportFontWithTables(fixture, "Inter-Regular.ttf", inter, namesMenu, unread, {});
			CHECK(firstPointer(unreadable.Imported) == "/StringTables/0");
			CHECK(unreadable.Imported.error().ToString().contains("Assets/Text/Menu.stringtable"));
			// A table that fails reports its own error alone: no locale is said to be missing from the tables then.
			Json missingWithLocale = Json::object();
			missingWithLocale["StringTables"] = Json::array({ std::format("{}", DialogueTableHandle) });
			missingWithLocale["Locales"] = Json::array({ "ja" });
			const TableImport missingTable = ImportFontWithTables(fixture, "Inter-Regular.ttf", inter, missingWithLocale, none, {});
			REQUIRE_FALSE(missingTable.Imported.has_value());
			REQUIRE(missingTable.Imported.error().GetIssues().size() == 1u);
			CHECK(missingTable.Imported.error().GetIssues().front().JsonPointer == "/StringTables/0");
			// More than 64 tables and more than 64 locales.
			Json tooManyTables = Json::object();
			tooManyTables["StringTables"] = Json::array();
			for (uint64_t index = 1; index <= MaxFontStringTables + 1; ++index)
				tooManyTables["StringTables"].push_back(std::format("{:016x}", 0x5D1A100000000000ull + index));
			CHECK(firstPointer(ImportFont(fixture, "Inter-Regular.ttf", inter, tooManyTables)) == "/StringTables");
			Json tooManyLocales = settings;
			tooManyLocales["Locales"] = Json::array();
			for (size_t index = 0; index <= MaxFontLocales; ++index)
				tooManyLocales["Locales"].push_back(std::format("l{}", index));
			CHECK(firstPointer(ImportWithDialogue(fixture, "Inter-Regular.ttf", inter, tooManyLocales).Imported) == "/Locales");
			// A null table is the settings' own error.
			Json withNull = Json::object();
			withNull["StringTables"] = Json::array({ nullptr });
			CHECK(firstPointer(ImportFont(fixture, "Inter-Regular.ttf", inter, withNull)) == "/StringTables/0");

			// A locale no listed table holds, and locales without tables.
			Json unknownLocale = settings;
			unknownLocale["Locales"] = Json::array({ "ja", "fr" });
			CHECK(firstPointer(ImportWithDialogue(fixture, "Inter-Regular.ttf", inter, unknownLocale).Imported) == "/Locales/1");
			Json orphanLocales = Json::object();
			orphanLocales["Locales"] = Json::array({ "ja" });
			CHECK(firstPointer(ImportFont(fixture, "Inter-Regular.ttf", inter, orphanLocales)) == "/Locales");
			Json badTag = settings;
			badTag["Locales"] = Json::array({ "ja", "J A" });
			CHECK(firstPointer(ImportWithDialogue(fixture, "Inter-Regular.ttf", inter, badTag).Imported) == "/Locales/1");
			Json repeated = settings;
			repeated["Locales"] = Json::array({ "ja", "JA" });
			CHECK(firstPointer(ImportWithDialogue(fixture, "Inter-Regular.ttf", inter, repeated).Imported) == "/Locales/1");

			// Ill-formed and oversized Characters.
			Json illFormed = Json::object();
			illFormed["Characters"] = std::string("A\xFF");
			CHECK(firstPointer(ImportFont(fixture, "Inter-Regular.ttf", inter, illFormed)) == "/Characters");
			Json oversized = Json::object();
			oversized["Characters"] = std::string(MaxFontCharacterBytes + 1, 'a');
			CHECK(firstPointer(ImportFont(fixture, "Inter-Regular.ttf", inter, oversized)) == "/Characters");

			// More than MaxFontRangeCodepoints beyond ASCII and Latin-1: Ranges at the limit and one character more, located
			// under /Characters without tables and under /StringTables with them; no glyph is rasterized first.
			Json tooMany = Json::object();
			tooMany["Ranges"] = Json::array({ Json{ { "First", 0x10000 }, { "Last", 0x1FFFF } } });
			tooMany["Characters"] = "\xE6\x97\xA5";
			CHECK(firstPointer(ImportFont(fixture, "Inter-Regular.ttf", inter, tooMany)) == "/Characters");
			tooMany["StringTables"] = Json::array({ std::format("{}", DialogueTableHandle) });
			tooMany.erase("Characters");
			CHECK(firstPointer(ImportWithDialogue(fixture, "Inter-Regular.ttf", inter, tooMany).Imported) == "/StringTables");
			// Within the limit, the same Ranges import (Inter has none of their glyphs).
			tooMany.erase("StringTables");
			const Result<ImportResult> atLimit = ImportFont(fixture, "Inter-Regular.ttf", inter, tooMany);
			CHECK_MESSAGE(atLimit.has_value(), atLimit.error().ToString());
		}

		// M53 (Docs/Decisions/0072-m53-fonts-from-text.md decisions 3E and 6; Roadmap M53's acceptance): Inter at its defaults
		// and the importer's other settings, the CFF Inter, the generated Glyphs.ttf, and Noto fonts with Ranges and
		// Fallbacks: version 6 bakes version 5's payloads, and only the cooked header's importer version is new.
		TEST_CASE("FontImporter: unchanged settings bake version 5's payload byte for byte")
		{
			Test::AssetTestFixture fixture;
			struct UnchangedSettingsFont
			{
				std::string_view Name{};
				Buffer Source{};
				Json Settings{};
			};
			Json small = Json::object();
			small["PixelSize"] = 24.0;
			small["Spread"] = 4.0;
			Json japanese = Json::object();
			japanese["Ranges"] = Json::array({ Json{ { "First", 0x3041 }, { "Last", 0x3096 } }, Json{ { "First", 0x65E5 }, { "Last", 0x65E5 } } });
			Json arabic = Json::object();
			arabic["Ranges"] = Json::array({ Json{ { "First", 0x0621 }, { "Last", 0x064A } } });
			arabic["Fallbacks"] = Json::array({ std::format("{}", AssetHandle(0x7A9A)) });
			const std::vector<UnchangedSettingsFont> fonts = {
				{ "Inter-Regular.ttf", ReadInter(), Json() },
				{ "Inter-Regular.ttf", ReadInter(), small },
				{ "Inter-Regular.otf", ReadFontFixture("Inter-Regular.otf"), Json() },
				{ "Glyphs.ttf", ReadFontFixture("Glyphs.ttf"), Json() },
				{ "NotoSansJP-Regular.otf", ReadFontFixture("NotoSansJP-Regular.otf"), japanese },
				{ "NotoSansArabic-Regular.ttf", ReadFontFixture("NotoSansArabic-Regular.ttf"), arabic },
			};
			XXH64Hasher hasher;
			for (const UnchangedSettingsFont& font : fonts)
			{
				CAPTURE(font.Name);
				const Result<ImportResult> imported = ImportFont(fixture, font.Name, font.Source, font.Settings);
				REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
				REQUIRE(imported->Artifacts.size() == 1);
				const Result<CookedArtifactView> cooked = ReadCookedArtifact(imported->Artifacts.front().Cooked);
				REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
				CHECK(cooked->Header.ImporterVersion == FontImporter::Version);
				CHECK(cooked->Header.FormatVersion == FontData::FormatVersion);
				hasher.UpdateU64(XXH64(cooked->Payload));
			}
			CHECK(hasher.Digest() == Version5PayloadsHash);
		}

		// C22.3 (decision 42; stream F, after stream S: the cooked Fallbacks are read only from FontData format 2, which
		// version 5 writes, decision 58).
		TEST_CASE("FontImporter: a font's Fallbacks are cooked in order and recorded as its dependencies, and invalid ones are refused under /Fallbacks")
		{
			Test::AssetTestFixture fixture;
			const AssetHandle arabic(0xA2AB);
			const AssetHandle japanese(0x7A9A);
			Json settings = Json::object();
			settings["Fallbacks"] = Json::array({ std::format("{}", arabic), std::format("{}", japanese) });
			const Result<ImportResult> imported = ImportFont(fixture, "Inter-Regular.ttf", ReadInter(), settings);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			CHECK(LoadFont(*imported)->Fallbacks == std::vector<AssetHandle>{ arabic, japanese });
			// Dependencies are sorted and unique (ImportResult's rule: 0x7A9A before 0xA2AB); a fallback need not exist yet.
			CHECK(imported->Dependencies == std::vector<AssetHandle>{ japanese, arabic });

			// Nine fallbacks, a null one and the font itself are Validation errors located under /Fallbacks.
			Json nine = Json::object();
			nine["Fallbacks"] = Json::array();
			for (uint64_t index = 1; index <= 9; ++index)
				nine["Fallbacks"].push_back(std::format("{:016x}", index));
			const Result<ImportResult> tooMany = ImportFont(fixture, "Inter-Regular.ttf", ReadInter(), nine);
			REQUIRE_FALSE(tooMany.has_value());
			CHECK(tooMany.error().GetCode() == ErrorCode::Validation);
			CHECK(tooMany.error().ToString().contains("/Fallbacks"));
			Json null = Json::object();
			null["Fallbacks"] = Json::array({ nullptr });
			const Result<ImportResult> withNull = ImportFont(fixture, "Inter-Regular.ttf", ReadInter(), null);
			REQUIRE_FALSE(withNull.has_value());
			CHECK(withNull.error().GetCode() == ErrorCode::Validation);
			REQUIRE_FALSE(withNull.error().GetIssues().empty());
			CHECK(withNull.error().GetIssues().front().JsonPointer == "/Fallbacks/0");
			// The font itself, after a valid fallback: located at its own index (the review of C22.3).
			Json self = Json::object();
			self["Fallbacks"] = Json::array({ std::format("{}", arabic), std::format("{}", ImportedFontHandle) });
			const Result<ImportResult> withSelf = ImportFont(fixture, "Inter-Regular.ttf", ReadInter(), self);
			REQUIRE_FALSE(withSelf.has_value());
			CHECK(withSelf.error().GetCode() == ErrorCode::Validation);
			REQUIRE_FALSE(withSelf.error().GetIssues().empty());
			CHECK(withSelf.error().GetIssues().front().JsonPointer == "/Fallbacks/1");
		}
	}

}
