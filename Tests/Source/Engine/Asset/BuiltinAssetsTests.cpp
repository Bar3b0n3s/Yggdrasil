#include "TestsPCH.h"

#include "Engine/Asset/BuiltinAssets.h"

#include "Engine/Asset/AudioClipData.h"
#include "Engine/Asset/BuiltinTextures.h"
#include "Engine/Asset/LutData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/FileSystem.h"
#include "Support/Fuzz.h"
#include "Support/TestData.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace Engine {

	static constexpr std::string_view ProceduralCubeEntry = R"({ "Handle": "0000000000000101", "Path": "engine://Meshes/Cube", "Type": "Mesh",
		"Source": "Procedural", "File": "", "Importer": "", "Settings": {}, "Generator": "" })";

	// A catalogue entry with every member; `members` is the text after "Path".
	static std::string MakeEntry(std::string_view handle, std::string_view path, std::string_view members)
	{
		return std::format(R"({{ "Handle": "{}", "Path": "{}", {} }})", handle, path, members);
	}

	// The Default font's entry with the members after "Type".
	static std::string MakeFontEntry(std::string_view members)
	{
		return MakeEntry("00000000000001c1", "engine://Fonts/Default", std::format(R"("Type": "Font", {})", members));
	}

	static std::string MakeCatalogue(std::initializer_list<std::string_view> entries)
	{
		std::string text = R"({ "Format": "EngineAssets", "Version": 1, "Assets": [ )";
		bool first = true;
		for (const std::string_view entry : entries)
		{
			text += first ? "" : ", ";
			text += entry;
			first = false;
		}
		text += " ] }";
		return text;
	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("BuiltinAssets: the handles lie in the reserved range and placeholders map to built-ins")
		{
			CHECK(IsBuiltinAssetHandle(BuiltinAssetHandles::CubeMesh));
			CHECK(IsBuiltinAssetHandle(BuiltinAssetHandles::SkyEnvironment));
			CHECK_FALSE(IsBuiltinAssetHandle(AssetHandle()));
			CHECK_FALSE(IsBuiltinAssetHandle(AssetHandle(0x400)));
			CHECK(GetPlaceholderHandle(AssetType::Mesh) == BuiltinAssetHandles::CubeMesh);
			CHECK(GetPlaceholderHandle(AssetType::Texture) == BuiltinAssetHandles::MissingTexture);
			CHECK(GetPlaceholderHandle(AssetType::Material) == BuiltinAssetHandles::ErrorMaterial);
			CHECK(GetPlaceholderHandle(AssetType::Font) == BuiltinAssetHandles::DefaultFont);
			CHECK(GetPlaceholderHandle(AssetType::AudioClip) == BuiltinAssetHandles::SilentClip);
			CHECK(IsBuiltinAssetHandle(BuiltinAssetHandles::ClickSound));
			CHECK(IsBuiltinAssetHandle(BuiltinAssetHandles::SilentClip));
			CHECK_FALSE(GetPlaceholderHandle(AssetType::Scene).IsValid());
			CHECK_FALSE(GetPlaceholderHandle(AssetType::Script).IsValid());
		}

		// Docs/Decisions/0030-m19-contract.md decision 20 (B-PRUNE-ENG, stream D): the built-ins every Engine.pak holds, since
		// the Runtime asks for them by handle with no asset referencing them, are the tonemap's blue noise and the Font
		// placeholder; each is a File or Generated entry of the catalogue, never a procedural one (those are generated, not
		// packaged).
		TEST_CASE("BuiltinAssets: every Engine.pak holds the blue-noise texture and the font placeholder")
		{
			const std::span<const AssetHandle> required = GetRuntimeRequiredBuiltinHandles();
			CHECK(std::vector<AssetHandle>(required.begin(), required.end()) == std::vector<AssetHandle>{ BuiltinAssetHandles::BlueNoiseTexture, BuiltinAssetHandles::DefaultFont });
			CHECK(std::ranges::find(required, GetPlaceholderHandle(AssetType::Font)) != required.end());
			const std::span<const BuiltinAssetEntry> procedural = GetProceduralBuiltinEntries();
			for (const AssetHandle handle : required)
			{
				CAPTURE(handle.ToString());
				CHECK(std::ranges::find(procedural, handle, &BuiltinAssetEntry::Handle) == procedural.end());
			}
		}

		TEST_CASE("BuiltinAssets: the procedural entries are the compiled-in meshes, materials, textures and the silent clip")
		{
			const std::span<const BuiltinAssetEntry> entries = GetProceduralBuiltinEntries();
			// M6's 15 (7 meshes, 2 materials, 5 textures, the silent clip), M21's four sprite textures, M26's particle texture and
			// its identity LUT, M31's dissolve noise, M47's water normal and foam maps, and M70's RopeTube mesh.
			REQUIRE(entries.size() == 25);
			std::set<std::string> paths;
			for (size_t index = 0; index < entries.size(); ++index)
			{
				CAPTURE(entries[index].Path);
				CHECK(IsBuiltinAssetHandle(entries[index].Handle));
				CHECK(entries[index].Source == BuiltinAssetSource::Procedural);
				CHECK(entries[index].Path.starts_with("engine://"));
				CHECK(entries[index].File.empty());
				CHECK(entries[index].Importer.empty());
				CHECK(entries[index].Settings.IsNull());
				CHECK(entries[index].Generator.empty());
				CHECK(paths.insert(entries[index].Path).second);
				if (index > 0)
					CHECK(entries[index - 1].Handle < entries[index].Handle);
			}
			CHECK(entries.front().Handle == BuiltinAssetHandles::CubeMesh);
			CHECK(entries.front().Path == "engine://Meshes/Cube");
			const auto silence = std::ranges::find(entries, BuiltinAssetHandles::SilentClip, &BuiltinAssetEntry::Handle);
			REQUIRE(silence != entries.end());
			CHECK(silence->Path == "engine://Audio/Silence");
			CHECK(silence->Type == AssetType::AudioClip);
			// M26 (Docs/Decisions/0037-m26-contract.md decision 15): the identity LUT, first of the built-in LUTs' block and the
			// last handle.
			CHECK(entries.back().Handle == BuiltinAssetHandles::IdentityLut);
			CHECK(entries.back().Path == std::format("engine://Luts/{}", BuiltinLutToString(BuiltinLut::Identity)));
			CHECK(entries.back().Type == AssetType::Lut);

			// M21 (Docs/Decisions/0032-m21-contract.md decision 7): the four sprite textures at their reserved handles, each
			// generated in code as the BuiltinTexture of its name.
			const std::array<std::pair<AssetHandle, BuiltinTexture>, 4> sprites = { {
				{ BuiltinAssetHandles::SpriteSquareTexture, BuiltinTexture::SpriteSquare },
				{ BuiltinAssetHandles::SpriteRoundedTexture, BuiltinTexture::SpriteRounded },
				{ BuiltinAssetHandles::SpriteBevelTexture, BuiltinTexture::SpriteBevel },
				{ BuiltinAssetHandles::SpriteCircleTexture, BuiltinTexture::SpriteCircle },
			} };
			for (const auto& [handle, sprite] : sprites)
			{
				CAPTURE(BuiltinTextureToString(sprite));
				const auto entry = std::ranges::find(entries, handle, &BuiltinAssetEntry::Handle);
				REQUIRE(entry != entries.end());
				CHECK(entry->Path == std::format("engine://Textures/{}", BuiltinTextureToString(sprite)));
				CHECK(entry->Type == AssetType::Texture);
				const Result<AssetRef<Asset>> created = CreateProceduralBuiltinAsset(handle);
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				const AssetRef<TextureData> texture = AssetCast<TextureData>(*created);
				REQUIRE(texture != nullptr);
				CHECK(std::ranges::equal(texture->Pixels, GenerateBuiltinSpriteTexture(sprite).Pixels));
			}

			// M26 (C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 7, stream P-B): the particle texture at its reserved
			// handle (ADR 0028's phase-3 ledger's 0x018b), generated in code.
			const auto particle = std::ranges::find(entries, BuiltinAssetHandles::ParticleTexture, &BuiltinAssetEntry::Handle);
			REQUIRE(particle != entries.end());
			CHECK(particle->Handle == AssetHandle(0x018b));
			CHECK(particle->Path == "engine://Textures/Particle");
			CHECK(particle->Type == AssetType::Texture);
			const Result<AssetRef<Asset>> created = CreateProceduralBuiltinAsset(BuiltinAssetHandles::ParticleTexture);
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			const AssetRef<TextureData> texture = AssetCast<TextureData>(*created);
			REQUIRE(texture != nullptr);
			CHECK(std::ranges::equal(texture->Pixels, GenerateBuiltinParticleTexture().Pixels));

			// M31 (Docs/Decisions/0046-m31-material-parameters.md decision 6): the dissolve noise at its reserved handle (ADR
			// 0042's phase-5 ledger's 0x018c), generated in code.
			const auto noise = std::ranges::find(entries, BuiltinAssetHandles::DissolveNoiseTexture, &BuiltinAssetEntry::Handle);
			REQUIRE(noise != entries.end());
			CHECK(noise->Handle == AssetHandle(0x018c));
			CHECK(noise->Path == "engine://Textures/DissolveNoise");
			CHECK(noise->Type == AssetType::Texture);
			const Result<AssetRef<Asset>> createdNoise = CreateProceduralBuiltinAsset(BuiltinAssetHandles::DissolveNoiseTexture);
			REQUIRE_MESSAGE(createdNoise.has_value(), createdNoise.error().ToString());
			const AssetRef<TextureData> noiseTexture = AssetCast<TextureData>(*createdNoise);
			REQUIRE(noiseTexture != nullptr);
			CHECK(std::ranges::equal(noiseTexture->Pixels, GenerateBuiltinDissolveNoiseTexture().Pixels));

			// M47 (Docs/Decisions/0065-m47-water.md decision 3): the water's normal and foam maps at their reserved handles (phase
			// 8's ledger's 0x018d and 0x018e), generated in code.
			for (const auto& [handle, value, path] : { std::tuple{ BuiltinAssetHandles::WaterNormalTexture, 0x018dull, "engine://Textures/WaterNormal" },
					 std::tuple{ BuiltinAssetHandles::WaterFoamTexture, 0x018eull, "engine://Textures/WaterFoam" } })
			{
				CAPTURE(path);
				const auto entry = std::ranges::find(entries, handle, &BuiltinAssetEntry::Handle);
				REQUIRE(entry != entries.end());
				CHECK(entry->Handle == AssetHandle(value));
				CHECK(entry->Path == path);
				CHECK(entry->Type == AssetType::Texture);
				const Result<AssetRef<Asset>> createdMap = CreateProceduralBuiltinAsset(handle);
				REQUIRE_MESSAGE(createdMap.has_value(), createdMap.error().ToString());
				const AssetRef<TextureData> map = AssetCast<TextureData>(*createdMap);
				REQUIRE(map != nullptr);
				const TextureData expected = handle == BuiltinAssetHandles::WaterNormalTexture ? GenerateBuiltinWaterNormalTexture() : GenerateBuiltinWaterFoamTexture();
				CHECK(std::ranges::equal(map->Pixels, expected.Pixels));
			}
		}

		TEST_CASE("BuiltinAssets: EngineAssets.json names exactly the compiled-in handles")
		{
			Result<std::string> text = FileSystem::ReadText(Test::GetRepositoryRoot() / "Resources" / BuiltinAssetCatalog::FileName);
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			Result<BuiltinAssetCatalog> catalog = BuiltinAssetCatalog::Parse(*text);
			REQUIRE_MESSAGE(catalog.has_value(), catalog.error().ToString());
			// The file is canonical (load then save is byte-identical, §6).
			CHECK(catalog->ToText() == *text);
			for (const BuiltinAssetEntry& procedural : GetProceduralBuiltinEntries())
			{
				CAPTURE(procedural.Path);
				const BuiltinAssetEntry* entry = catalog->Find(procedural.Handle);
				REQUIRE(entry != nullptr);
				CHECK(*entry == procedural);
			}
			const BuiltinAssetEntry* font = catalog->Find(BuiltinAssetHandles::DefaultFont);
			REQUIRE(font != nullptr);
			CHECK(font->Path == "engine://Fonts/Default");
			CHECK(font->Source == BuiltinAssetSource::File);
			CHECK(font->File == "Fonts/Inter-Regular.ttf");
			CHECK(font->Importer == "Font");
			CHECK(catalog->FindByPath("engine://Environments/Studio") != nullptr);
			CHECK(catalog->FindByPath("engine://Environments/Sky") != nullptr);
			// The tonemap's dither texture, generated by the editor (M8, Renderer/BlueNoise.h).
			const BuiltinAssetEntry* noise = catalog->Find(BuiltinAssetHandles::BlueNoiseTexture);
			REQUIRE(noise != nullptr);
			CHECK(noise->Path == "engine://Textures/BlueNoise");
			CHECK(noise->Type == AssetType::Texture);
			CHECK(noise->Source == BuiltinAssetSource::Generated);
			CHECK(noise->Generator == "BlueNoise");
			// Every File entry's file is committed.
			for (const BuiltinAssetEntry& entry : catalog->GetEntries())
			{
				if (entry.Source == BuiltinAssetSource::File)
					CHECK(FileSystem::Exists(Test::GetRepositoryRoot() / "Resources" / entry.File));
			}
			// The File entries (the Default font, the two environments and the ten sound effect presets of M12) and the Generated
			// blue noise (M8).
			CHECK(catalog->GetEntries().size() == GetProceduralBuiltinEntries().size() + 14);
		}

		// ADR 0028's phase-2 ledger ("Texture compression") and Docs/Decisions/0034-m23-contract.md decision 13: the built-in
		// procedural textures, M21's four sprite textures among them, are generated in code and never pass through the
		// TextureImporter, whose Compression Auto would store BC blocks; no built-in texture is a File entry, the blue noise is
		// generated (Renderer/BlueNoise.h), and the default font's atlas is FontData's own bytes, never a texture. M26's
		// particle texture is procedural and never compressed too (ADR 0028's phase-3 ledger, Docs/Decisions/0037-m26-contract.md
		// decision 27).
		TEST_CASE("BuiltinAssets: the built-in textures, the sprite textures among them, are never block-compressed")
		{
			Result<std::string> text = FileSystem::ReadText(Test::GetRepositoryRoot() / "Resources" / BuiltinAssetCatalog::FileName);
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			Result<BuiltinAssetCatalog> catalog = BuiltinAssetCatalog::Parse(*text);
			REQUIRE_MESSAGE(catalog.has_value(), catalog.error().ToString());
			size_t procedural = 0;
			for (const BuiltinAssetEntry& entry : catalog->GetEntries())
			{
				if (entry.Type != AssetType::Texture)
					continue;
				CAPTURE(entry.Path);
				CHECK(entry.Source != BuiltinAssetSource::File);
				CHECK(entry.Importer.empty());
				if (entry.Source != BuiltinAssetSource::Procedural)
					continue;
				++procedural;
				const Result<AssetRef<Asset>> created = CreateProceduralBuiltinAsset(entry.Handle);
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				const AssetRef<TextureData> texture = AssetCast<TextureData>(*created);
				REQUIRE(texture != nullptr);
				CHECK_FALSE(GetTextureBlockCodec(texture->Format).has_value());
			}
			// White, Black, FlatNormal, Checker, Missing, M21's SpriteSquare, SpriteRounded, SpriteBevel and SpriteCircle, M26's
			// Particle, M31's DissolveNoise and M47's WaterNormal and WaterFoam.
			CHECK(procedural == 13);
			const BuiltinAssetEntry* font = catalog->Find(BuiltinAssetHandles::DefaultFont);
			REQUIRE(font != nullptr);
			CHECK(font->Type == AssetType::Font);
			CHECK(font->Importer == "Font");
		}

		TEST_CASE("BuiltinAssets: a catalogue with settings and generated entries round-trips and finds its entries")
		{
			const std::string text = MakeCatalogue({
				ProceduralCubeEntry,
				R"({ "Handle": "0000000000000186", "Path": "engine://Textures/BlueNoise", "Type": "Texture", "Source": "Generated",
				     "File": "", "Importer": "", "Settings": {}, "Generator": "BlueNoise" })",
				R"({ "Handle": "0000000000000202", "Path": "engine://Environments/Sky", "Type": "Environment", "Source": "File",
				     "File": "Environments/Sky.hdr", "Importer": "Environment", "Settings": { "ClampLuminance": true }, "Generator": "" })",
			});
			Result<BuiltinAssetCatalog> catalog = BuiltinAssetCatalog::Parse(text);
			REQUIRE_MESSAGE(catalog.has_value(), catalog.error().ToString());
			REQUIRE(catalog->GetEntries().size() == 3);
			const BuiltinAssetEntry* noise = catalog->Find(AssetHandle(0x186));
			REQUIRE(noise != nullptr);
			CHECK(noise->Source == BuiltinAssetSource::Generated);
			CHECK(noise->Generator == "BlueNoise");
			CHECK(noise->Settings.IsNull());
			const BuiltinAssetEntry* sky = catalog->FindByPath("engine://Environments/Sky");
			REQUIRE(sky != nullptr);
			CHECK(sky->Handle == BuiltinAssetHandles::SkyEnvironment);
			CHECK(sky->Type == AssetType::Environment);
			CHECK_FALSE(sky->Settings.IsNull());
			CHECK(catalog->Find(BuiltinAssetHandles::SphereMesh) == nullptr);
			CHECK(catalog->FindByPath("engine://Meshes/Sphere") == nullptr);

			// The canonical text parses back to the same entries and writes the same text.
			const std::string canonical = catalog->ToText();
			CHECK(canonical.contains("\t\t\t\"Settings\": {},\n"));
			Result<BuiltinAssetCatalog> again = BuiltinAssetCatalog::Parse(canonical);
			REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
			CHECK(std::ranges::equal(again->GetEntries(), catalog->GetEntries()));
			CHECK(again->ToText() == canonical);
		}

		TEST_CASE("BuiltinAssets: 1,000 seeded mutations of the catalogue never crash" * doctest::test_suite(Test::FuzzSuite))
		{
			// The seed: Resources/EngineAssets.json. A catalogue the parser accepts writes canonical text that parses back to the
			// same entries.
			const Result<std::string> seed = FileSystem::ReadText(Test::GetRepositoryRoot() / "Resources" / BuiltinAssetCatalog::FileName);
			REQUIRE_MESSAGE(seed.has_value(), seed.error().ToString());
			// About one mutation in a hundred is a catalogue the reader accepts, so a tenth of the sequence (the Debug unit run's
			// --fuzz-scale=0.1, ADR 0024 decision 14) holds too few to check both outcomes: the minimum is the whole count.
			constexpr uint64_t Iterations = 1000;
			const Test::FuzzRun run = Test::RunFuzzCase(0xB1A55E7, Iterations, [&seed](Random& random, uint64_t /*index*/)
			{
				std::string mutated = *seed;
				Test::MutateText(mutated, random);
				const Result<BuiltinAssetCatalog> catalog = BuiltinAssetCatalog::Parse(mutated);
				if (!catalog.has_value())
				{
					const ErrorCode code = catalog.error().GetCode();
					CHECK((code == ErrorCode::Parse || code == ErrorCode::Validation || code == ErrorCode::UnsupportedVersion));
					return false;
				}
				const Result<BuiltinAssetCatalog> again = BuiltinAssetCatalog::Parse(catalog->ToText());
				REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
				CHECK(std::ranges::equal(again->GetEntries(), catalog->GetEntries()));
				return true;
			}, Iterations);
			if (Test::IsFuzzSample(run.Range))
			{
				CHECK(run.Counts.Rejected > 0);
				CHECK(run.Counts.Accepted > 0);
			}
		}

		TEST_CASE("BuiltinAssets: malformed catalogues are located errors")
		{
			struct BadCatalogue
			{
				std::string Name{};
				std::string Text{};
				ErrorCode Code = ErrorCode::Validation;
				std::string Pointer{};
			};
			const std::string sphere = MakeEntry("0000000000000102", "engine://Meshes/Sphere",
				R"("Type": "Mesh", "Source": "Procedural", "File": "", "Importer": "", "Settings": {}, "Generator": "")");
			const std::string fontMembers = R"("Source": "File", "File": "Fonts/A.ttf", "Importer": "Font", "Settings": {}, "Generator": "")";
			const std::vector<BadCatalogue> cases = {
				{ "not JSON", "{", ErrorCode::Parse, "" },
				{ "wrong format", R"({ "Format": "Project", "Version": 1, "Assets": [] })", ErrorCode::Validation, "/Format" },
				{ "newer version", R"({ "Format": "EngineAssets", "Version": 2, "Assets": [] })", ErrorCode::UnsupportedVersion, "/Version" },
				{ "unknown root member", R"({ "Format": "EngineAssets", "Version": 1, "Assets": [], "Extra": 1 })", ErrorCode::Validation, "" },
				{ "assets not an array", R"({ "Format": "EngineAssets", "Version": 1, "Assets": {} })", ErrorCode::Validation, "/Assets" },
				{ "repeated handle", MakeCatalogue({ ProceduralCubeEntry, ProceduralCubeEntry }), ErrorCode::Validation, "/Assets/1" },
				{ "unsorted", MakeCatalogue({ sphere, ProceduralCubeEntry }), ErrorCode::Validation, "/Assets/1" },
				{ "repeated path",
					MakeCatalogue({ ProceduralCubeEntry, MakeEntry("00000000000001c1", "engine://Meshes/Cube", std::format(R"("Type": "Font", {})", fontMembers)) }),
					ErrorCode::Validation, "/Assets/1" },
				{ "outside the range", MakeCatalogue({ MakeEntry("0000000000000400", "engine://Fonts/Default", std::format(R"("Type": "Font", {})", fontMembers)) }),
					ErrorCode::Validation, "/Assets/0/Handle" },
				{ "null handle", MakeCatalogue({ MakeEntry("0000000000000000", "engine://Fonts/Default", std::format(R"("Type": "Font", {})", fontMembers)) }),
					ErrorCode::Validation, "/Assets/0/Handle" },
				{ "not an engine path",
					MakeCatalogue({ MakeEntry("00000000000001c1", "Assets/Default.ttf", std::format(R"("Type": "Font", {})", fontMembers)) }),
					ErrorCode::Validation, "/Assets/0/Path" },
				{ "a sub-asset path",
					MakeCatalogue({ MakeEntry("00000000000001c1", "engine://Fonts/Default#atlas", std::format(R"("Type": "Font", {})", fontMembers)) }),
					ErrorCode::Validation, "/Assets/0/Path" },
				{ "unknown type",
					MakeCatalogue({ MakeEntry("00000000000001c1", "engine://Fonts/Default", std::format(R"("Type": "Typeface", {})", fontMembers)) }),
					ErrorCode::Validation, "/Assets/0/Type" },
				{ "type None", MakeCatalogue({ MakeEntry("00000000000001c1", "engine://Fonts/Default", std::format(R"("Type": "None", {})", fontMembers)) }),
					ErrorCode::Validation, "/Assets/0/Type" },
				{ "unknown source",
					MakeCatalogue({ MakeFontEntry(R"("Source": "Disk", "File": "Fonts/A.ttf", "Importer": "Font", "Settings": {}, "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0/Source" },
				{ "file without a file", MakeCatalogue({ MakeFontEntry(R"("Source": "File", "File": "", "Importer": "Font", "Settings": {}, "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0/File" },
				{ "file without importer",
					MakeCatalogue({ MakeFontEntry(R"("Source": "File", "File": "Fonts/A.ttf", "Importer": "", "Settings": {}, "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0/Importer" },
				{ "file with generator",
					MakeCatalogue({ MakeFontEntry(R"("Source": "File", "File": "Fonts/A.ttf", "Importer": "Font", "Settings": {}, "Generator": "X")") }),
					ErrorCode::Validation, "/Assets/0/Generator" },
				{ "file escaping", MakeCatalogue({ MakeFontEntry(R"("Source": "File", "File": "../A.ttf", "Importer": "Font", "Settings": {}, "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0/File" },
				{ "settings not an object",
					MakeCatalogue({ MakeFontEntry(R"("Source": "File", "File": "Fonts/A.ttf", "Importer": "Font", "Settings": [], "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0/Settings" },
				{ "generated without generator",
					MakeCatalogue({ MakeFontEntry(R"("Source": "Generated", "File": "", "Importer": "", "Settings": {}, "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0/Generator" },
				{ "generated with a file",
					MakeCatalogue({ MakeFontEntry(R"("Source": "Generated", "File": "Fonts/A.ttf", "Importer": "", "Settings": {}, "Generator": "X")") }),
					ErrorCode::Validation, "/Assets/0/File" },
				{ "generated with settings",
					MakeCatalogue({ MakeFontEntry(R"("Source": "Generated", "File": "", "Importer": "", "Settings": { "Size": 1 }, "Generator": "X")") }),
					ErrorCode::Validation, "/Assets/0/Settings" },
				{ "procedural with an importer",
					MakeCatalogue({ MakeEntry("0000000000000101", "engine://Meshes/Cube",
						R"("Type": "Mesh", "Source": "Procedural", "File": "", "Importer": "Gltf", "Settings": {}, "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0/Importer" },
				{ "procedural the engine cannot generate",
					MakeCatalogue({ MakeFontEntry(R"("Source": "Procedural", "File": "", "Importer": "", "Settings": {}, "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0" },
				{ "procedural of the wrong type",
					MakeCatalogue({ MakeEntry("0000000000000101", "engine://Meshes/Cube",
						R"("Type": "Texture", "Source": "Procedural", "File": "", "Importer": "", "Settings": {}, "Generator": "")") }),
					ErrorCode::Validation, "/Assets/0" },
				{ "missing member",
					MakeCatalogue({ MakeEntry("0000000000000101", "engine://Meshes/Cube",
						R"("Type": "Mesh", "Source": "Procedural", "File": "", "Importer": "", "Settings": {})") }),
					ErrorCode::Validation, "/Assets/0" },
				{ "unknown entry member",
					MakeCatalogue({ MakeEntry("0000000000000101", "engine://Meshes/Cube",
						R"("Type": "Mesh", "Source": "Procedural", "File": "", "Importer": "", "Settings": {}, "Generator": "", "Size": 1)") }),
					ErrorCode::Validation, "/Assets/0" },
			};
			for (const BadCatalogue& bad : cases)
			{
				CAPTURE(bad.Name);
				const Result<BuiltinAssetCatalog> catalog = BuiltinAssetCatalog::Parse(bad.Text);
				REQUIRE_FALSE(catalog.has_value());
				CAPTURE(catalog.error().ToString());
				CHECK(catalog.error().GetCode() == bad.Code);
				if (bad.Code != ErrorCode::Parse)
				{
					REQUIRE(catalog.error().GetLocation().JsonPointer.has_value());
					CHECK(*catalog.error().GetLocation().JsonPointer == bad.Pointer);
				}
			}
		}

		TEST_CASE("BuiltinAssets: every procedural built-in is generated and valid")
		{
			for (const BuiltinAssetEntry& entry : GetProceduralBuiltinEntries())
			{
				CAPTURE(entry.Path);
				Result<AssetRef<Asset>> asset = CreateProceduralBuiltinAsset(entry.Handle);
				REQUIRE_MESSAGE(asset.has_value(), asset.error().ToString());
				CHECK((*asset)->GetAssetType() == entry.Type);
				if (const AssetRef<MeshData> mesh = AssetCast<MeshData>(*asset))
					CHECK(ValidateMeshData(*mesh).has_value());
				if (const AssetRef<TextureData> texture = AssetCast<TextureData>(*asset))
					CHECK(ValidateTextureData(*texture).has_value());
				if (const AssetRef<LutData> lut = AssetCast<LutData>(*asset))
					CHECK(ValidateLutData(*lut).has_value());
			}
			// The silent clip (M12): 0.1 s of 48 kHz mono 16-bit zeros, already decoded.
			Result<AssetRef<Asset>> silence = CreateProceduralBuiltinAsset(BuiltinAssetHandles::SilentClip);
			REQUIRE_MESSAGE(silence.has_value(), silence.error().ToString());
			const AssetRef<AudioClipData> clip = AssetCast<AudioClipData>(*silence);
			REQUIRE(clip != nullptr);
			CHECK(clip->Encoding == AudioClipEncoding::Pcm16);
			CHECK(clip->SampleRate == 48000);
			CHECK(clip->ChannelCount == 1);
			CHECK(clip->FrameCount == 4800);
			CHECK_FALSE(clip->Stream);
			CHECK(clip->Bytes.size() == 4800 * sizeof(int16_t));
			CHECK(std::ranges::all_of(clip->Bytes, [](std::byte value)
			{
				return value == std::byte{ 0 };
			}));
			CHECK(GetAudioClipDuration(*clip) == doctest::Approx(0.1));
			Result<AssetRef<Asset>> notProcedural = CreateProceduralBuiltinAsset(BuiltinAssetHandles::DefaultFont);
			REQUIRE_FALSE(notProcedural.has_value());
			CHECK(notProcedural.error().GetCode() == ErrorCode::NotFound);
			const MaterialData error = CreateBuiltinMaterial(BuiltinMaterial::Error);
			CHECK(error.Emissive != glm::vec3(0.0f));
			const MaterialData standard = CreateBuiltinMaterial(BuiltinMaterial::Default);
			CHECK(standard.BaseColor == glm::vec4(1.0f));
			CHECK(standard.Roughness == 0.5f);
		}
	}

}
