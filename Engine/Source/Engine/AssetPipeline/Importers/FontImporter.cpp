#include "EnginePCH.h"
#include "Engine/AssetPipeline/Importers/FontImporter.h"

#include "Engine/Asset/FontData.h"
#include "Engine/Asset/StringTableData.h"
#include "Engine/AssetPipeline/Private/FontShaping.h"
#include "Engine/AssetPipeline/Private/TrueTypeFont.h"
#include "Engine/AssetPipeline/Private/TrueTypeTables.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Random.h"
#include "Engine/Core/Utf8.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace {

		// One glyph of the atlas being built: its codepoint (0 for a glyph only shaping reaches), glyph index, metrics,
		// distance-field box, atlas position and, once the boxes are packed, its distance field.
		struct BakedGlyph
		{
			uint32_t Codepoint = 0;
			int32_t Glyph = 0;
			int32_t Advance = 0; // font units
			TrueTypeGlyphBox Box{};
			uint32_t AtlasX = 0;
			uint32_t AtlasY = 0;
			TrueTypeGlyphSdf Sdf{};
		};

		// An inclusive codepoint range of the imported character set.
		struct CodepointRange
		{
			uint32_t First = 0;
			uint32_t Last = 0;
		};

	}

	namespace Utils {

		// ASCII printable characters and Latin-1's printable half (§7.4: "ASCII + Latin-1"): every font's character set, and
		// the glyphs the importer kerns (FontImporter.h).
		static constexpr std::array<CodepointRange, 2> FontCharacterSet = { { { 0x20, 0x7E }, { 0xA0, 0xFF } } };
		// The largest range the FontImportSettings Generate hook keeps, so its MaxFontCharacterRanges ranges stay within
		// MaxFontRangeCodepoints.
		static constexpr uint32_t MaxGeneratedRangeCodepoints = static_cast<uint32_t>(MaxFontRangeCodepoints / MaxFontCharacterRanges);
		// Free pixels between two glyphs of the atlas, so bilinear sampling at a glyph's edge never reads its neighbour.
		static constexpr uint32_t AtlasGlyphGap = 1;
		// The distance-field value of an outline (stb_truetype's on-edge value): larger inside, smaller outside.
		static constexpr float SdfEdgeValue = 128.0f;
		// The smallest atlas side tried.
		static constexpr uint32_t MinAtlasSize = 16;

		// M53 (Docs/Decisions/0072-m53-fonts-from-text.md decision 3E): the control codepoints a gathered string or Characters
		// never adds (C0, DEL and C1).
		[[nodiscard]] static bool IsControlCodepoint(uint32_t codepoint)
		{
			return codepoint <= 0x1F || (codepoint >= 0x7F && codepoint <= 0x9F);
		}

		// Whether `a` and `b` are equal ignoring ASCII case (byte-wise otherwise), as string table locales are compared.
		[[nodiscard]] static bool EqualsIgnoringAsciiCase(std::string_view a, std::string_view b)
		{
			const auto lower = [](char character)
			{
				return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
			};
			return a.size() == b.size() && std::ranges::equal(a, b, {}, lower, lower);
		}

		// Appends the codepoints of the well-formed UTF-8 sequences of `text` to `codepoints`, controls left out; an ill-formed
		// byte adds nothing (the Validate hook refuses ill-formed Characters, and string table values are validated UTF-8).
		static void AppendTextCodepoints(std::string_view text, std::vector<uint32_t>& codepoints)
		{
			static constexpr std::array<uint32_t, 5> LeadMasks = { 0x00, 0x7F, 0x1F, 0x0F, 0x07 };
			size_t offset = 0;
			while (offset < text.size())
			{
				const size_t length = GetUtf8SequenceLength(text, offset);
				if (length == 0)
				{
					++offset;
					continue;
				}
				uint32_t codepoint = static_cast<unsigned char>(text[offset]) & LeadMasks[length];
				for (size_t index = 1; index < length; ++index)
					codepoint = (codepoint << 6U) | (static_cast<unsigned char>(text[offset + index]) & 0x3FU);
				offset += length;
				if (!IsControlCodepoint(codepoint))
					codepoints.push_back(codepoint);
			}
		}

		// The codepoints gathered from string tables (decision 3E), as a fixed set of U+0000 to U+10FFFF marked while each string
		// is decoded, each listed the first time it is marked: the memory stays bounded whatever the tables hold (the set's
		// 136 KiB and one entry per distinct codepoint), and the work is the strings' length plus sorting the distinct ones.
		class GatheredCodepoints
		{
		public:
			GatheredCodepoints()
				: m_Present(static_cast<size_t>(MaxFontRangeCodepoint) + 1, false)
			{
			}

			// Marks the codepoints of the well-formed UTF-8 sequences of `text`, controls left out (AppendTextCodepoints' rules).
			void Add(std::string_view text)
			{
				m_Scratch.clear();
				AppendTextCodepoints(text, m_Scratch);
				for (const uint32_t codepoint : m_Scratch)
				{
					if (!m_Present[codepoint])
					{
						m_Present[codepoint] = true;
						m_Marked.push_back(codepoint);
					}
				}
			}

			// The marked codepoints in ascending order, taken from the set (it holds none afterwards).
			[[nodiscard]] std::vector<uint32_t> TakeSorted()
			{
				std::ranges::sort(m_Marked);
				return std::move(m_Marked);
			}
		private:
			std::vector<bool> m_Present;
			std::vector<uint32_t> m_Marked;  // each marked codepoint once, in the order first marked
			std::vector<uint32_t> m_Scratch; // one string's codepoints
		};

		// `locale` made a locale tag (IsLocaleTag) for the Generate hook: its ASCII letters, digits and '-', after a letter
		// when it does not start with one, cut to MaxStringTableLocaleBytes.
		[[nodiscard]] static std::string MakeLocaleTag(std::string_view locale)
		{
			std::string tag;
			for (const char character : locale)
			{
				const bool letter = (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
				if (letter || (character >= '0' && character <= '9') || character == '-')
					tag.push_back(character);
			}
			if (tag.empty() || !((tag.front() >= 'A' && tag.front() <= 'Z') || (tag.front() >= 'a' && tag.front() <= 'z')))
				tag.insert(tag.begin(), 'x');
			if (tag.size() > MaxStringTableLocaleBytes)
				tag.resize(MaxStringTableLocaleBytes);
			return tag;
		}

		// The codepoints `ranges` names, overlaps counted in each range (FontImporter.h's limit).
		[[nodiscard]] static uint64_t CountRangeCodepoints(std::span<const FontCharacterRange> ranges)
		{
			uint64_t count = 0;
			for (const FontCharacterRange& range : ranges)
				count += range.Last >= range.First ? static_cast<uint64_t>(range.Last - range.First) + 1 : 0;
			return count;
		}

		// The "FontCharacterRange" Validate hook: First at most Last (the field ranges bound each).
		static void ValidateFontCharacterRange(const FontCharacterRange& range, ValidationContext& context)
		{
			if (range.First > range.Last)
				context.Error("Last", std::format("must be at least First (U+{:04X}), got U+{:04X}", range.First, range.Last));
		}

		// The "FontCharacterRange" Generate hook: a reversed range is turned around.
		static void GenerateFontCharacterRange(FontCharacterRange& range, Random& /*random*/)
		{
			if (range.First > range.Last)
				std::swap(range.First, range.Last);
		}

		// The "FontImportSettings" Validate hook: the limits on Ranges that bound the baker's work, and the rules on Fallbacks
		// that need no handle of the font's own (at most MaxFontFallbacks, none null; Import refuses the font itself).
		static void ValidateFontImportSettings(const FontImportSettings& settings, ValidationContext& context)
		{
			if (settings.Ranges.size() > MaxFontCharacterRanges)
				context.Error("Ranges", std::format("must hold at most {} ranges (got {})", MaxFontCharacterRanges, settings.Ranges.size()));
			const uint64_t codepoints = CountRangeCodepoints(settings.Ranges);
			if (codepoints > MaxFontRangeCodepoints)
				context.Error("Ranges", std::format("must name at most {} codepoints in all (got {})", MaxFontRangeCodepoints, codepoints));

			if (settings.Fallbacks.size() > MaxFontFallbacks)
				context.Error("Fallbacks", std::format("must name at most {} fonts (got {})", MaxFontFallbacks, settings.Fallbacks.size()));
			context.PushKey("Fallbacks");
			for (size_t index = 0; index < settings.Fallbacks.size(); ++index)
			{
				if (!settings.Fallbacks[index].IsValid())
					context.Error(std::to_string(index), "must name a font, not null");
			}
			context.PopKey();

			// M53 (decision 3D): the tables, the locale filter and Characters.
			if (settings.StringTables.size() > MaxFontStringTables)
				context.Error("StringTables", std::format("must name at most {} string tables (got {})", MaxFontStringTables, settings.StringTables.size()));
			context.PushKey("StringTables");
			for (size_t index = 0; index < settings.StringTables.size(); ++index)
			{
				if (!settings.StringTables[index].IsValid())
					context.Error(std::to_string(index), "must name a string table, not null");
			}
			context.PopKey();
			if (settings.Locales.size() > MaxFontLocales)
				context.Error("Locales", std::format("must hold at most {} locales (got {})", MaxFontLocales, settings.Locales.size()));
			if (!settings.Locales.empty() && settings.StringTables.empty())
				context.Error("Locales", "chooses locales of string tables, but StringTables names none");
			context.PushKey("Locales");
			for (size_t index = 0; index < settings.Locales.size(); ++index)
			{
				const std::string& locale = settings.Locales[index];
				if (!IsLocaleTag(locale))
				{
					context.Error(std::to_string(index), std::format("must be a locale tag: 1 to {} ASCII letters, digits and '-', starting with a letter", MaxStringTableLocaleBytes));
					continue;
				}
				for (size_t earlier = 0; earlier < index; ++earlier)
				{
					if (EqualsIgnoringAsciiCase(settings.Locales[earlier], locale))
					{
						context.Error(std::to_string(index), std::format("repeats the locale '{}' (locales are compared ignoring ASCII case)", settings.Locales[earlier]));
						break;
					}
				}
			}
			context.PopKey();
			if (settings.Characters.size() > MaxFontCharacterBytes)
				context.Error("Characters", std::format("must hold at most {} bytes (got {})", MaxFontCharacterBytes, settings.Characters.size()));
			if (!IsValidUtf8(settings.Characters))
				context.Error("Characters", std::format("must be well-formed UTF-8 (byte {} starts no valid sequence)", FindInvalidUtf8(settings.Characters)));
		}

		// The "FontImportSettings" Generate hook: at most MaxFontCharacterRanges ranges (each already turned around by its own
		// hook), each cut to MaxGeneratedRangeCodepoints codepoints; Fallbacks without its null handles, cut to
		// MaxFontFallbacks.
		static void GenerateFontImportSettings(FontImportSettings& settings, Random& /*random*/)
		{
			if (settings.Ranges.size() > MaxFontCharacterRanges)
				settings.Ranges.resize(MaxFontCharacterRanges);
			for (FontCharacterRange& range : settings.Ranges)
				range.Last = std::min(range.Last, range.First + (MaxGeneratedRangeCodepoints - 1));
			std::erase_if(settings.Fallbacks, [](const TypedAssetHandle<AssetType::Font>& fallback)
			{
				return !fallback.IsValid();
			});
			if (settings.Fallbacks.size() > MaxFontFallbacks)
				settings.Fallbacks.resize(MaxFontFallbacks);

			// M53 (decision 3D): StringTables without its nulls, cut to MaxFontStringTables; Locales made tags, unique ignoring
			// ASCII case (a repeat gets an 'x' and its index), cut to MaxFontLocales, and none without a table; Characters cut
			// at a UTF-8 boundary to MaxFontCharacterBytes, its ill-formed bytes dropped.
			std::erase_if(settings.StringTables, [](const TypedAssetHandle<AssetType::StringTable>& table)
			{
				return !table.IsValid();
			});
			if (settings.StringTables.size() > MaxFontStringTables)
				settings.StringTables.resize(MaxFontStringTables);
			if (settings.StringTables.empty())
				settings.Locales.clear();
			if (settings.Locales.size() > MaxFontLocales)
				settings.Locales.resize(MaxFontLocales);
			for (size_t index = 0; index < settings.Locales.size(); ++index)
			{
				std::string tag = MakeLocaleTag(settings.Locales[index]);
				const auto repeated = [&settings, index](std::string_view candidate)
				{
					return std::ranges::any_of(settings.Locales.begin(), settings.Locales.begin() + static_cast<std::ptrdiff_t>(index), [candidate](const std::string& earlier)
					{
						return EqualsIgnoringAsciiCase(earlier, candidate);
					});
				};
				for (size_t suffix = index; repeated(tag); ++suffix)
					tag = std::format("x{}", suffix);
				settings.Locales[index] = std::move(tag);
			}
			std::string characters;
			size_t offset = 0;
			while (offset < settings.Characters.size())
			{
				const size_t length = GetUtf8SequenceLength(settings.Characters, offset);
				if (length == 0)
				{
					++offset;
					continue;
				}
				if (characters.size() + length > MaxFontCharacterBytes)
					break;
				characters.append(settings.Characters, offset, length);
				offset += length;
			}
			settings.Characters = std::move(characters);
		}

		// The rule on Fallbacks that the Validate hook cannot check, since only the import knows the font's handle `font`:
		// no fallback is the font itself, each such element a Validation error located at /Fallbacks/<index>.
		[[nodiscard]] static Status ValidateFallbacksOfFont(const FontImportSettings& settings, AssetHandle font)
		{
			ValidationContext context;
			context.PushKey("Fallbacks");
			for (size_t index = 0; index < settings.Fallbacks.size(); ++index)
			{
				if (settings.Fallbacks[index].GetHandle() == font)
					context.Error(std::to_string(index), std::format("must not name the font itself ({})", font));
			}
			context.PopKey();
			return context.ToStatus("FontImportSettings");
		}

		// The cooked chain of a font imported with `settings` (FontData::Fallbacks): its Fallbacks' handles, in order.
		[[nodiscard]] static std::vector<AssetHandle> GetFallbackHandles(const FontImportSettings& settings)
		{
			std::vector<AssetHandle> handles;
			handles.reserve(settings.Fallbacks.size());
			for (const TypedAssetHandle<AssetType::Font>& fallback : settings.Fallbacks)
				handles.push_back(fallback.GetHandle());
			return handles;
		}

		// True when `codepoint` is one of FontCharacterSet's, the glyphs the importer kerns.
		[[nodiscard]] static bool IsInBaseCharacterSet(uint32_t codepoint)
		{
			return std::ranges::any_of(FontCharacterSet, [codepoint](const CodepointRange& range)
			{
				return codepoint >= range.First && codepoint <= range.Last;
			});
		}

		// The codepoints a font with `settings` bakes: FontCharacterSet, the settings' Ranges, Characters' codepoints and
		// `gathered` (M53: the string tables', decision 3E), sorted and unique. Errors: Validation located under /StringTables
		// (or /Characters for a font without tables) when the set beyond FontCharacterSet holds more than
		// MaxFontRangeCodepoints.
		[[nodiscard]] static Result<std::vector<uint32_t>> GetCharacterSet(const FontImportSettings& settings, std::span<const uint32_t> gathered)
		{
			std::vector<uint32_t> codepoints;
			const auto append = [&codepoints](uint32_t first, uint32_t last)
			{
				for (uint64_t codepoint = first; codepoint <= last; ++codepoint)
					codepoints.push_back(static_cast<uint32_t>(codepoint));
			};
			for (const CodepointRange& range : FontCharacterSet)
				append(range.First, range.Last);
			for (const FontCharacterRange& range : settings.Ranges)
				append(range.First, range.Last);
			AppendTextCodepoints(settings.Characters, codepoints);
			for (const uint32_t codepoint : gathered)
			{
				if (!IsControlCodepoint(codepoint))
					codepoints.push_back(codepoint);
			}
			std::ranges::sort(codepoints);
			const auto [duplicates, end] = std::ranges::unique(codepoints);
			codepoints.erase(duplicates, end);

			const auto beyond = static_cast<uint64_t>(std::ranges::count_if(codepoints, [](uint32_t codepoint)
			{
				return !IsInBaseCharacterSet(codepoint);
			}));
			if (beyond > MaxFontRangeCodepoints)
			{
				ValidationContext context;
				context.Error(settings.StringTables.empty() ? "Characters" : "StringTables",
					std::format("bake {} codepoints beyond ASCII and Latin-1 (Ranges, Characters and the string tables' text), more than the {} a font bakes", beyond, MaxFontRangeCodepoints));
				return std::unexpected(context.ToStatus("FontImportSettings").error());
			}
			return codepoints;
		}

		[[nodiscard]] static Result<FontImportSettings> ReadSettings(const Json& settings, const TypeRegistry& registry)
		{
			FontImportSettings result;
			if (settings.is_null())
				return result;
			const StructInfo* type = registry.FindStruct<FontImportSettings>();
			if (type == nullptr)
				return MakeError(ErrorCode::InvalidState, "the type registry has no FontImportSettings (RegisterAssetPipelineTypes was not called)");
			ReadContext context;
			context.Strict = true;
			ENGINE_TRY(type->FromJson(&result, JsonReader(settings), context));
			return result;
		}

		// M53 (decision 3E): the codepoints of every string Loc.Get can return from the settings' StringTables in their
		// Locales (each table's every locale when Locales is empty): an entry's value for the locale, else its fallback
		// locale's, controls left out, sorted and unique (GatheredCodepoints: each string is decoded as it is read, never
		// stored). Each table is looked up by handle (a recorded lookup) and its source read through the import (a recorded
		// read), then parsed strictly with the import's registry, as its own importer parses it. Errors: Validation located
		// under /StringTables/<index> for a table that does not resolve to a standalone StringTable asset, cannot be read or
		// does not parse (its own error in the message), every such issue reported at once; and, only when every table was
		// read, under /Locales/<index> for a locale no listed table holds.
		[[nodiscard]] static Result<std::vector<uint32_t>> GatherTableCodepoints(ImportContext& context, const FontImportSettings& settings)
		{
			// Without tables there is nothing to gather (the Validate hook refuses Locales then).
			if (settings.StringTables.empty())
				return std::vector<uint32_t>{};
			GatheredCodepoints gathered;
			std::vector<bool> held(settings.Locales.size(), false);
			// Whether every table resolved, read and parsed: only then is a locale no table holds an error of its own.
			bool allRead = true;
			ValidationContext validation;
			validation.PushKey("StringTables");
			for (size_t index = 0; index < settings.StringTables.size(); ++index)
			{
				const AssetHandle handle = settings.StringTables[index].GetHandle();
				const std::optional<ImportAssetLookupEntry> asset = context.FindAsset(handle);
				if (!asset.has_value())
				{
					validation.Error(std::to_string(index), std::format("names {}, which no asset of the project is", handle));
					allRead = false;
					continue;
				}
				if (asset->Kind != AssetMetaKind::Asset || asset->Type != AssetType::StringTable)
				{
					const std::string_view kind = asset->Kind != AssetMetaKind::Asset ? "a dependency file" : AssetTypeToString(asset->Type);
					validation.Error(std::to_string(index), std::format("names '{}', which is {}, not a standalone string table", asset->SourcePath.ToString(), kind));
					allRead = false;
					continue;
				}
				const std::string tablePath = asset->SourcePath.ToString();
				Result<Buffer> bytes = context.ReadDependency(asset->SourcePath);
				if (!bytes.has_value())
				{
					validation.Error(std::to_string(index), std::format("names '{}', which cannot be read: {}", tablePath, bytes.error().ToString()));
					allRead = false;
					continue;
				}
				StringTableLoadReport report;
				const Result<StringTableData> table = StringTableFromText(AsStringView(*bytes), context.GetRegistry(), report, true);
				if (!table.has_value())
				{
					validation.Error(std::to_string(index), std::format("names '{}', which does not parse: {}", tablePath, table.error().ToString()));
					allRead = false;
					continue;
				}

				// The chosen locales of this table, by index in its Locales.
				std::vector<size_t> chosen;
				for (size_t locale = 0; locale < table->Locales.size(); ++locale)
				{
					bool wanted = settings.Locales.empty();
					for (size_t filter = 0; filter < settings.Locales.size(); ++filter)
					{
						if (EqualsIgnoringAsciiCase(settings.Locales[filter], table->Locales[locale]))
						{
							held[filter] = true;
							wanted = true;
						}
					}
					if (wanted)
						chosen.push_back(locale);
				}
				const std::string& fallback = table->Locales.front();
				for (const StringTableEntry& entry : table->Entries)
				{
					for (const size_t locale : chosen)
					{
						auto value = entry.Values.find(table->Locales[locale]);
						if (value == entry.Values.end())
							value = entry.Values.find(fallback);
						if (value != entry.Values.end())
							gathered.Add(value->second);
					}
				}
			}
			validation.PopKey();
			validation.PushKey("Locales");
			for (size_t index = 0; index < settings.Locales.size(); ++index)
			{
				if (allRead && !held[index])
					validation.Error(std::to_string(index), std::format("chooses the locale '{}', which no listed string table holds", settings.Locales[index]));
			}
			validation.PopKey();
			ENGINE_TRY(validation.ToStatus("FontImportSettings"));
			return gathered.TakeSorted();
		}

		// Places the boxes of the glyphs with a distance field on shelves, in codepoint order, into a `size` x `size` atlas:
		// left to right, a new shelf below the tallest box of the previous one when the next box does not fit. Returns false
		// when they do not all fit.
		[[nodiscard]] static bool PackGlyphs(std::vector<BakedGlyph>& glyphs, uint32_t size)
		{
			uint32_t x = 0;
			uint32_t y = 0;
			uint32_t shelfHeight = 0;
			for (BakedGlyph& glyph : glyphs)
			{
				const uint32_t width = glyph.Box.Width;
				const uint32_t height = glyph.Box.Height;
				if (width == 0)
					continue;
				if (width > size || height > size)
					return false;
				if (x + width > size)
				{
					y += shelfHeight + AtlasGlyphGap;
					x = 0;
					shelfHeight = 0;
				}
				if (y + height > size)
					return false;
				glyph.AtlasX = x;
				glyph.AtlasY = y;
				x += width + AtlasGlyphGap;
				shelfHeight = std::max(shelfHeight, height);
			}
			return true;
		}

		// The FontGlyph of `glyph`, packed in an atlas `atlasSize` pixels on a side, with its field copied into `atlas`.
		[[nodiscard]] static FontGlyph MakeFontGlyph(const BakedGlyph& glyph, float unitsPerEm, float pixelsPerEm, uint32_t atlasSize, Buffer& atlas)
		{
			FontGlyph out;
			out.Codepoint = glyph.Codepoint;
			out.GlyphIndex = static_cast<uint32_t>(glyph.Glyph);
			out.Advance = static_cast<float>(glyph.Advance) / unitsPerEm;
			// The field is its box, packed at (AtlasX, AtlasY) (TrueTypeFont::RenderGlyphSdf).
			const TrueTypeGlyphSdf& sdf = glyph.Sdf;
			if (sdf.Width != 0)
			{
				for (uint32_t row = 0; row < sdf.Height; ++row)
				{
					const auto rowStart = sdf.Pixels.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(row) * sdf.Width);
					const size_t target = (static_cast<size_t>(glyph.AtlasY) + row) * atlasSize + glyph.AtlasX;
					std::copy(rowStart, rowStart + sdf.Width, atlas.begin() + static_cast<std::ptrdiff_t>(target));
				}
				// The bitmap's top-left corner lies at (OffsetX, OffsetY) pixels from the pen, y down; plane coordinates are
				// em units, y up.
				const float size = static_cast<float>(atlasSize);
				out.PlaneMin = { static_cast<float>(sdf.OffsetX) / pixelsPerEm, -static_cast<float>(sdf.OffsetY + static_cast<int32_t>(sdf.Height)) / pixelsPerEm };
				out.PlaneMax = { static_cast<float>(sdf.OffsetX + static_cast<int32_t>(sdf.Width)) / pixelsPerEm, -static_cast<float>(sdf.OffsetY) / pixelsPerEm };
				out.AtlasMin = { static_cast<float>(glyph.AtlasX) / size, static_cast<float>(glyph.AtlasY) / size };
				out.AtlasMax = { static_cast<float>(glyph.AtlasX + sdf.Width) / size, static_cast<float>(glyph.AtlasY + sdf.Height) / size };
			}
			return out;
		}

		// The smallest power-of-two atlas side the glyphs' boxes fit in, with their positions set. Errors: ImportFailed when
		// they need more than MaxFontAtlasSize.
		[[nodiscard]] static Result<uint32_t> PackAtlas(std::vector<BakedGlyph>& glyphs, std::string_view name)
		{
			for (uint32_t size = MinAtlasSize; size <= MaxFontAtlasSize; size *= 2)
			{
				if (PackGlyphs(glyphs, size))
					return size;
			}
			return std::unexpected(Error(ErrorCode::ImportFailed, std::format("the glyphs of '{}' do not fit in a {}x{} atlas", name, MaxFontAtlasSize, MaxFontAtlasSize))
					.WithHint("lower PixelSize or Spread, or name fewer codepoints in Ranges, Characters or the StringTables"));
		}

	}

	Result<FontData> FontImporter::Bake(std::span<const std::byte> source, const FontImportSettings& settings, std::string_view name, FontBakeReport& report,
		std::span<const uint32_t> gathered)
	{
		report = FontBakeReport{};
		ENGINE_TRY_ASSIGN(const std::vector<uint32_t> characterSet, Utils::GetCharacterSet(settings, gathered));
		ENGINE_TRY_ASSIGN(const TrueTypeFont font, WithContext(TrueTypeFont::Open(source), std::format("while reading the font '{}'", name)));
		const float unitsPerEm = static_cast<float>(font.GetUnitsPerEm());

		// Glyphs in codepoint order; only those of ASCII and Latin-1 are kerned (FontImporter.h).
		std::vector<BakedGlyph> glyphs;
		std::vector<TrueTypeGlyphEntry> entries;
		for (const uint32_t codepoint : characterSet)
		{
			const std::optional<int32_t> glyph = font.FindGlyph(codepoint);
			if (!glyph.has_value())
				continue;
			BakedGlyph baked;
			baked.Codepoint = codepoint;
			baked.Glyph = *glyph;
			baked.Advance = font.GetGlyphMetrics(*glyph).Advance;
			glyphs.push_back(std::move(baked));
			if (Utils::IsInBaseCharacterSet(codepoint))
				entries.push_back({ .Codepoint = codepoint, .Glyph = static_cast<uint16_t>(*glyph) });
		}
		report.Glyphs = static_cast<uint32_t>(glyphs.size());
		if (glyphs.empty())
			return MakeError(ErrorCode::ImportFailed, "the font '{}' has no glyph for any character of ASCII, Latin-1, its Ranges, its Characters or its tables", name);

		// Version 5: the glyphs shaping reaches from the baked codepoints that none of them maps to, after them by glyph
		// index (FontImporter.h).
		const size_t codepointGlyphCount = glyphs.size();
		std::vector<uint32_t> bakedCodepoints;
		std::vector<uint32_t> bakedGlyphs;
		bakedCodepoints.reserve(codepointGlyphCount);
		for (const BakedGlyph& glyph : glyphs)
		{
			bakedCodepoints.push_back(glyph.Codepoint);
			bakedGlyphs.push_back(static_cast<uint32_t>(glyph.Glyph));
		}
		std::ranges::sort(bakedGlyphs);
		const auto [repeated, uniqueEnd] = std::ranges::unique(bakedGlyphs);
		bakedGlyphs.erase(repeated, uniqueEnd);
		ENGINE_TRY_ASSIGN(const FontShapingClosure closure, WithContext(Utils::FindFontShapingClosure(source, bakedCodepoints), std::format("while finding the glyphs shaping reaches in '{}'", name)));
		for (const uint32_t glyph : closure.Glyphs)
		{
			if (std::ranges::binary_search(bakedGlyphs, glyph))
				continue;
			BakedGlyph shaped;
			shaped.Glyph = static_cast<int32_t>(glyph);
			shaped.Advance = font.GetGlyphMetrics(shaped.Glyph).Advance;
			glyphs.push_back(std::move(shaped));
			++report.ShapingGlyphs;
		}
		report.Glyphs = static_cast<uint32_t>(glyphs.size());

		const TrueTypeVerticalMetrics vertical = font.GetVerticalMetrics();
		if (vertical.Ascent < 0 || vertical.Descent > 0)
		{
			return MakeError(ErrorCode::ImportFailed, "the font '{}' has inverted vertical metrics (ascent {}, descent {})", name, vertical.Ascent,
				vertical.Descent);
		}

		// Measure and pack first: a field costs memory and solver work for each of its pixels, so a character set that
		// cannot fit the atlas fails before any field is rasterized. The field reaches 0 and 255 at Spread pixels outside and
		// inside the outline; the padding holds that range.
		const int32_t padding = static_cast<int32_t>(std::ceil(settings.Spread));
		for (BakedGlyph& glyph : glyphs)
		{
			ENGINE_TRY_ASSIGN(glyph.Box, WithContext(font.GetGlyphSdfBox(glyph.Glyph, settings.PixelSize, padding), std::format("while measuring U+{:04X} (glyph {}) of '{}'", glyph.Codepoint, glyph.Glyph, name)));
		}
		ENGINE_TRY_ASSIGN(const uint32_t atlasSize, Utils::PackAtlas(glyphs, name));
		report.AtlasSize = atlasSize;

		const float valuePerPixel = Utils::SdfEdgeValue / settings.Spread;
		for (BakedGlyph& glyph : glyphs)
		{
			if (glyph.Box.Width == 0)
				continue;
			ENGINE_TRY_ASSIGN(glyph.Sdf, WithContext(font.RenderGlyphSdf(glyph.Glyph, glyph.Box, settings.PixelSize, valuePerPixel), std::format("while rasterizing U+{:04X} (glyph {}) of '{}'", glyph.Codepoint, glyph.Glyph, name)));
			++report.RasterizedGlyphs;
		}

		FontData data;
		data.PixelSize = settings.PixelSize;
		data.Spread = settings.Spread;
		data.Ascent = static_cast<float>(vertical.Ascent) / unitsPerEm;
		data.Descent = static_cast<float>(vertical.Descent) / unitsPerEm;
		data.LineGap = static_cast<float>(vertical.LineGap) / unitsPerEm;
		data.AtlasWidth = atlasSize;
		data.AtlasHeight = atlasSize;
		data.AtlasPixels.assign(static_cast<size_t>(atlasSize) * atlasSize, std::byte{ 0 });

		// The codepoint glyphs in codepoint order; every baked glyph once by glyph index, a codepoint glyph with its smallest
		// codepoint (the first in codepoint order) and a glyph only shaping reaches with Codepoint 0.
		data.Glyphs.reserve(codepointGlyphCount);
		data.IndexedGlyphs.reserve(glyphs.size());
		for (size_t index = 0; index < glyphs.size(); ++index)
		{
			const FontGlyph out = Utils::MakeFontGlyph(glyphs[index], unitsPerEm, settings.PixelSize, atlasSize, data.AtlasPixels);
			if (index < codepointGlyphCount)
				data.Glyphs.push_back(out);
			data.IndexedGlyphs.push_back(out);
		}
		std::ranges::stable_sort(data.IndexedGlyphs, {}, &FontGlyph::GlyphIndex);
		const auto [laterCodepoints, indexedEnd] = std::ranges::unique(data.IndexedGlyphs, {}, &FontGlyph::GlyphIndex);
		data.IndexedGlyphs.erase(laterCodepoints, indexedEnd);
		data.UnitsPerEm = static_cast<uint32_t>(font.GetUnitsPerEm());

		ENGINE_TRY_ASSIGN(const std::vector<TrueTypeKerningEntry> kerning, WithContext(Utils::ReadTrueTypeKerning(source, entries), std::format("while reading the kerning of '{}'", name)));
		data.Kerning.reserve(kerning.size());
		for (const TrueTypeKerningEntry& pair : kerning)
			data.Kerning.push_back({ .First = pair.First, .Second = pair.Second, .Advance = static_cast<float>(pair.Adjustment) / unitsPerEm });

		// The subset shaping reads: the baked codepoints (and the mirrored forms right-to-left runs draw) and every baked
		// glyph, by its index.
		std::vector<uint32_t> subsetGlyphs;
		subsetGlyphs.reserve(data.IndexedGlyphs.size());
		for (const FontGlyph& glyph : data.IndexedGlyphs)
			subsetGlyphs.push_back(glyph.GlyphIndex);
		ENGINE_TRY_ASSIGN(data.ShapingSource, WithContext(Utils::SubsetFontForShaping(source, closure.Codepoints, subsetGlyphs), std::format("while subsetting '{}' for shaping", name)));

		ENGINE_TRY(WithContext(ValidateFontData(data), std::format("while baking the font '{}'", name)));
		return data;
	}

	std::span<const std::string_view> FontImporter::GetExtensions() const
	{
		static constexpr std::array<std::string_view, 2> Extensions = { ".ttf", ".otf" };
		return Extensions;
	}

	Result<ImportResult> FontImporter::Import(ImportContext& context, const AssetMetadata& metadata) const
	{
		const std::string sourcePath = context.GetSourcePath().ToString();
		ENGINE_TRY_ASSIGN(const FontImportSettings settings, WithContext(Utils::ReadSettings(context.GetSettings(), context.GetRegistry()), std::format("while reading the import settings of '{}'", sourcePath)));
		ENGINE_TRY(WithContext(Utils::ValidateFallbacksOfFont(settings, metadata.Handle), std::format("while reading the import settings of '{}'", sourcePath)));
		ENGINE_TRY_ASSIGN(const std::vector<uint32_t> gathered, WithContext(Utils::GatherTableCodepoints(context, settings), std::format("while gathering the characters of '{}'", sourcePath)));
		FontBakeReport report;
		ENGINE_TRY_ASSIGN(FontData font, Bake(context.GetSourceBytes(), settings, sourcePath, report, gathered));
		// The chain's fallbacks (C22.3, Docs/Decisions/0033-m22-contract.md decision 42), cooked in order and recorded as the
		// import's dependencies, sorted and unique, so an export that prunes keeps them; a fallback need not exist yet.
		font.Fallbacks = Utils::GetFallbackHandles(settings);

		ImportResult result;
		result.Artifacts.push_back(ImportedArtifact{ .Handle = metadata.Handle, .Type = AssetType::Font, .SubAssetKey = {}, .Cooked = CookFont(font, Version) });
		result.Dependencies = font.Fallbacks;
		std::ranges::sort(result.Dependencies);
		const auto [duplicates, end] = std::ranges::unique(result.Dependencies);
		result.Dependencies.erase(duplicates, end);
		return result;
	}

	Status FontImporter::ValidateSource(std::span<const std::byte> source)
	{
		return Utils::ValidateTrueTypeTables(source);
	}

	void FontImporter::RegisterTypes(TypeRegistry& registry)
	{
		// The rules across fields and elements (First at most Last; the number of ranges and of their codepoints) are Validate
		// hooks, so a bad range is located at its own element and an exceeded limit at /Ranges.
		registry.Struct<FontCharacterRange>("FontCharacterRange", "An inclusive range of Unicode codepoints a font bakes besides ASCII and Latin-1.")
			.Field("First", &FontCharacterRange::First, "The range's first codepoint.",
				{ .Min = static_cast<double>(MinFontRangeCodepoint), .Max = static_cast<double>(MaxFontRangeCodepoint) })
			.Field("Last", &FontCharacterRange::Last, "The range's last codepoint, at least First.",
				{ .Min = static_cast<double>(MinFontRangeCodepoint), .Max = static_cast<double>(MaxFontRangeCodepoint) })
			.Validate(&Utils::ValidateFontCharacterRange)
			.Generate(&Utils::GenerateFontCharacterRange);

		registry.Struct<FontImportSettings>("FontImportSettings", "How a TTF or OTF font is baked into a signed-distance-field atlas.")
			.Field("PixelSize", &FontImportSettings::PixelSize, "Atlas pixels per em the glyphs are rasterized at.",
				{ .Min = 16.0, .Max = 128.0, .Unit = "px" })
			.Field("Spread", &FontImportSettings::Spread, "The distance field's range in atlas pixels on each side of an outline.",
				{ .Min = 1.0, .Max = 32.0, .Unit = "px" })
			.Field("Ranges", &FontImportSettings::Ranges, "Codepoint ranges baked besides ASCII and Latin-1; codepoints the font lacks are left out.")
			.Field("Fallbacks", &FontImportSettings::Fallbacks,
				"Fonts a text in this font falls back to, in order, for a codepoint it lacks; at most 8, recorded as the import's dependencies.")
			.Field("StringTables", &FontImportSettings::StringTables,
				"String tables whose strings in Locales the font bakes, besides Ranges and Characters; at most 64. Editing one reimports the font.")
			.Field("Locales", &FontImportSettings::Locales,
				"The locales of StringTables whose strings are baked (an entry without one bakes its fallback's); empty: every locale; at most 64.")
			.Field("Characters", &FontImportSettings::Characters,
				"Characters baked besides ASCII, Latin-1, Ranges and the tables' strings, such as a UI's literal texts; UTF-8, at most 16384 bytes.")
			.Validate(&Utils::ValidateFontImportSettings)
			.Generate(&Utils::GenerateFontImportSettings);
	}

}
