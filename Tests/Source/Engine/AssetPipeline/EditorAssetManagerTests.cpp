#include "TestsPCH.h"

#include "Engine/AssetPipeline/EditorAssetManager.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/CookedFormat.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/EnvironmentData.h"
#include "Engine/Asset/FontData.h"
#include "Engine/Asset/IEnvironmentBaker.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/AssetPipeline/AssetCache.h"
#include "Engine/AssetPipeline/AssetHotReloader.h"
#include "Engine/AssetPipeline/IAssetImporter.h"
#include "Engine/AssetPipeline/Importers/EnvironmentImporter.h"
#include "Engine/AssetPipeline/Importers/FontImporter.h"
#include "Engine/AssetPipeline/Importers/StringTableImporter.h"
#include "Engine/AssetPipeline/Importers/TextureImporter.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Support/AssetTestFixture.h"
#include "Support/ExpectLog.h"
#include "Support/TestData.h"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <initializer_list>
#include <map>
#include <mutex>
#include <vector>

namespace Engine {

	namespace {

		// Copies files of Tests/Data/Assets/Gltf (paths relative to it) into project://<destination><path>, as another
		// program would (not through the manager's writer).
		void CopyGltfFixtures(Test::AssetTestFixture& fixture, std::initializer_list<std::string_view> files,
			std::string_view destination = "Assets/Models/")
		{
			for (const std::string_view file : files)
			{
				Result<Buffer> bytes = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Gltf/" + std::string(file)));
				REQUIRE_MESSAGE(bytes.has_value(), bytes.error().ToString());
				fixture.WriteProjectFile(std::string(destination) + std::string(file), *bytes);
			}
		}

		// The "Type" of the .meta at project://<relative> ("Texture", "Dependency", ...).
		std::string ReadMetaType(Test::AssetTestFixture& fixture, std::string_view relative)
		{
			Result<AssetMetadata> meta = ParseAssetMetadata(AsStringView(fixture.ReadProjectFile(relative)));
			REQUIRE_MESSAGE(meta.has_value(), meta.error().ToString());
			return meta->Kind == AssetMetaKind::Dependency ? std::string(AssetMetadata::DependencyTypeName) : std::string(AssetTypeToString(meta->Type));
		}

		bool HasTextureSubAsset(const AssetMetadata& metadata)
		{
			return std::ranges::any_of(metadata.SubAssets, [](const SubAssetEntry& entry)
			{
				return entry.Type == AssetType::Texture;
			});
		}

		// Polls at `seconds`, then drains the main-thread queue (the start of the next frame).
		void RunFrame(Test::AssetTestFixture& fixture, double seconds)
		{
			fixture.GetManager().Update(seconds);
			static_cast<void>(fixture.GetMainThreadQueue().Drain());
		}

		size_t CountDiagnostics(const AssetManager& manager, std::string_view code, AssetHandle asset)
		{
			return static_cast<size_t>(std::ranges::count_if(manager.GetDiagnostics(), [code, asset](const AssetDiagnostic& diagnostic)
			{
				return diagnostic.Code == code && diagnostic.Asset == asset;
			}));
		}

		// ".counted" files are PNGs imported as textures; every Import call is counted.
		class CountingTextureImporter final : public IAssetImporter
		{
		public:
			explicit CountingTextureImporter(uint32_t& importCount)
				: m_ImportCount(&importCount)
			{
			}

			[[nodiscard]] std::string_view GetId() const override { return "CountingTexture"; }
			[[nodiscard]] uint32_t GetVersion() const override { return 1; }
			[[nodiscard]] AssetType GetMainType() const override { return AssetType::Texture; }
			[[nodiscard]] std::span<const std::string_view> GetExtensions() const override
			{
				static constexpr std::string_view Extensions[] = { ".counted" };
				return Extensions;
			}
			[[nodiscard]] std::string_view GetSettingsTypeName() const override { return {}; }

			[[nodiscard]] Result<ImportResult> Import(ImportContext& context, const AssetMetadata& metadata) const override
			{
				++*m_ImportCount; // inline JobSystem: every import runs on the test's thread
				ENGINE_TRY_ASSIGN(Buffer cooked, TextureImporter::ImportTextureFromMemory(context.GetSourceBytes(), { .Usage = TextureUsage::Color, .GenerateMips = false }, "Counted"));
				ImportResult result;
				result.Artifacts.push_back({ .Handle = metadata.Handle, .Type = AssetType::Texture, .SubAssetKey = {}, .Cooked = std::move(cooked) });
				return result;
			}
		private:
			uint32_t* m_ImportCount = nullptr; // documented back-reference: the test's counter outlives the fixture
		};

		// The cooked Prefab document {"Format": "Prefab", "Version": 1, <member>: <value>}: the test importers' artifacts,
		// which the built-in Prefab loader reads.
		Result<Buffer> CookTestDocument(std::string_view member, Json value)
		{
			Json document = Json::object();
			document["Format"] = "Prefab";
			document["Version"] = 1;
			document[std::string(member)] = std::move(value);
			return CookDocument(AssetType::Prefab, document, 1);
		}

		// The import counts of the test importers, by source path; thread-safe, for fixtures with worker threads.
		class ImportCounts
		{
		public:
			void Add(const std::string& source)
			{
				std::scoped_lock lock(m_Mutex);
				++m_Counts[source];
			}

			[[nodiscard]] uint32_t Get(const std::string& source) const
			{
				std::scoped_lock lock(m_Mutex);
				const auto found = m_Counts.find(source);
				return found == m_Counts.end() ? 0 : found->second;
			}

			[[nodiscard]] bool IsEmpty() const
			{
				std::scoped_lock lock(m_Mutex);
				return m_Counts.empty();
			}
		private:
			mutable std::mutex m_Mutex; // guards m_Counts
			std::map<std::string, uint32_t> m_Counts;
		};

		// ".leaf" files: a JSON document {"Value": <number>}, imported as one Prefab artifact holding the value.
		class LeafImporter final : public IAssetImporter
		{
		public:
			explicit LeafImporter(ImportCounts& counts)
				: m_Counts(&counts)
			{
			}

			[[nodiscard]] std::string_view GetId() const override { return "TestLeaf"; }
			[[nodiscard]] uint32_t GetVersion() const override { return 1; }
			[[nodiscard]] AssetType GetMainType() const override { return AssetType::Prefab; }
			[[nodiscard]] std::span<const std::string_view> GetExtensions() const override
			{
				static constexpr std::string_view Extensions[] = { ".leaf" };
				return Extensions;
			}
			[[nodiscard]] std::string_view GetSettingsTypeName() const override { return {}; }

			[[nodiscard]] Result<ImportResult> Import(ImportContext& context, const AssetMetadata& metadata) const override
			{
				m_Counts->Add(context.GetSourcePath().ToString());
				ENGINE_TRY_ASSIGN(const Json document, JsonReader::Parse(AsStringView(context.GetSourceBytes())));
				ENGINE_TRY_ASSIGN(const int64_t value, JsonReader(document).ReadMember<int64_t>("Value"));
				ENGINE_TRY_ASSIGN(Buffer cooked, CookTestDocument("Value", Json(value)));
				ImportResult result;
				result.Artifacts.push_back({ .Handle = metadata.Handle, .Type = AssetType::Prefab, .SubAssetKey = {}, .Cooked = std::move(cooked) });
				return result;
			}
		private:
			ImportCounts* m_Counts = nullptr; // documented back-reference: the test's counts outlive the fixture
		};

		// ".pack" files: a JSON document {"Files": ["<relative path>", ...]} like a glTF's buffers and images. Each file is
		// read as a dependency and becomes a sub-asset "file:<index>", unless a standalone asset is registered at its path,
		// which the pack references by handle instead (§6.4's standalone-texture reuse).
		class PackImporter final : public IAssetImporter
		{
		public:
			explicit PackImporter(ImportCounts& counts)
				: m_Counts(&counts)
			{
			}

			[[nodiscard]] std::string_view GetId() const override { return "TestPack"; }
			[[nodiscard]] uint32_t GetVersion() const override { return 1; }
			[[nodiscard]] AssetType GetMainType() const override { return AssetType::Prefab; }
			[[nodiscard]] std::span<const std::string_view> GetExtensions() const override
			{
				static constexpr std::string_view Extensions[] = { ".pack" };
				return Extensions;
			}
			[[nodiscard]] std::string_view GetSettingsTypeName() const override { return {}; }

			[[nodiscard]] Result<std::vector<VfsPath>> ListDependencyFiles(std::span<const std::byte> source, const VfsPath& sourcePath) const override
			{
				ENGINE_TRY_ASSIGN(const Json document, JsonReader::Parse(AsStringView(source)));
				ENGINE_TRY_ASSIGN(const JsonReader files, JsonReader(document).GetMember("Files"));
				ENGINE_TRY_ASSIGN(const size_t count, files.GetArraySize());
				std::vector<VfsPath> paths;
				for (size_t index = 0; index < count; ++index)
				{
					ENGINE_TRY_ASSIGN(const JsonReader element, files.GetElement(index));
					ENGINE_TRY_ASSIGN(const std::string relative, element.ReadString());
					ENGINE_TRY_ASSIGN(VfsPath path, sourcePath.GetParent().Join(relative));
					paths.push_back(std::move(path));
				}
				std::ranges::sort(paths);
				paths.erase(std::ranges::unique(paths).begin(), paths.end());
				return paths;
			}

			[[nodiscard]] Result<ImportResult> Import(ImportContext& context, const AssetMetadata& metadata) const override
			{
				m_Counts->Add(context.GetSourcePath().ToString());
				ENGINE_TRY_ASSIGN(const std::vector<VfsPath> files, ListDependencyFiles(context.GetSourceBytes(), context.GetSourcePath()));
				ImportResult result;
				ENGINE_TRY_ASSIGN(Buffer main, CookTestDocument("Files", Json(files.size())));
				result.Artifacts.push_back({ .Handle = metadata.Handle, .Type = AssetType::Prefab, .SubAssetKey = {}, .Cooked = std::move(main) });
				std::vector<ImportedArtifact> subAssets;
				for (size_t index = 0; index < files.size(); ++index)
				{
					const std::optional<ImportAssetLookupEntry> standalone = context.FindAsset(files[index]);
					if (standalone.has_value() && standalone->Kind == AssetMetaKind::Asset)
					{
						result.Dependencies.push_back(standalone->Handle);
						continue;
					}
					ENGINE_TRY_ASSIGN(const Buffer bytes, context.ReadDependency(files[index]));
					const std::string key = std::format("file:{}", index);
					ENGINE_TRY_ASSIGN(Buffer cooked, CookTestDocument("Bytes", Json(bytes.size())));
					subAssets.push_back({ .Handle = DeriveSubAssetHandle(metadata.Handle, key), .Type = AssetType::Prefab, .SubAssetKey = key, .Cooked = std::move(cooked) });
				}
				std::ranges::sort(subAssets, std::less<>(), &ImportedArtifact::SubAssetKey);
				for (ImportedArtifact& subAsset : subAssets)
					result.Artifacts.push_back(std::move(subAsset));
				std::ranges::sort(result.Dependencies);
				return result;
			}
		private:
			ImportCounts* m_Counts = nullptr; // documented back-reference: the test's counts outlive the fixture
		};

		// Registers both test importers with the fixture (before OpenProject).
		void RegisterTestImporters(Test::AssetTestFixture& fixture, ImportCounts& counts)
		{
			fixture.GetImporters().Register(CreateScope<LeafImporter>(counts));
			fixture.GetImporters().Register(CreateScope<PackImporter>(counts));
		}

		// The "Value" of a loaded leaf, or -1.
		int64_t ReadLeafValue(const AssetRef<Asset>& asset)
		{
			const AssetRef<PrefabData> prefab = AssetCast<PrefabData>(asset);
			if (prefab == nullptr || prefab->Document == nullptr)
				return -1;
			const Result<int64_t> value = JsonReader(*prefab->Document).ReadMember<int64_t>("Value");
			return value.value_or(-1);
		}

		std::string MakeLeafText(int64_t value)
		{
			return std::format("{{\"Value\": {}}}", value);
		}

		// M8: a flat (uncompressed) Radiance RGBE image of `width` x width / 2 texels of radiance `rgb`, which EnvironmentImporter
		// decodes.
		Buffer MakeFlatHdr(uint32_t width, const glm::vec3& rgb)
		{
			const std::string header = std::format("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {} +X {}\n", width / 2, width);
			const std::span<const std::byte> headerBytes = AsBytes(header);
			Buffer bytes(headerBytes.begin(), headerBytes.end());
			const float largest = std::max({ rgb.r, rgb.g, rgb.b });
			int exponent = 0;
			const float mantissa = std::frexp(largest, &exponent); // largest = mantissa * 2^exponent, mantissa in [0.5, 1)
			const float scale = mantissa * 256.0f / largest;
			const std::array<std::byte, 4> texel = { static_cast<std::byte>(static_cast<uint8_t>(rgb.r * scale)),
				static_cast<std::byte>(static_cast<uint8_t>(rgb.g * scale)), static_cast<std::byte>(static_cast<uint8_t>(rgb.b * scale)),
				static_cast<std::byte>(static_cast<uint8_t>(exponent + 128)) };
			for (uint32_t index = 0; index < width * (width / 2); ++index)
				bytes.insert(bytes.end(), texel.begin(), texel.end());
			return bytes;
		}

		// M8: a valid environment as a GPU bake would cook it (a 4² skybox with its 3 mips, the 256² x 7 specular cube, every
		// texel binary16 `half`) with distinct SH coefficients.
		EnvironmentData MakeBakedEnvironment(uint16_t half)
		{
			const auto fill = [half](uint32_t faceSize, uint32_t mipCount)
			{
				CubeMapData cube{ .FaceSize = faceSize, .MipCount = mipCount, .Texels = Buffer(ComputeCubeMapByteSize(faceSize, mipCount)) };
				for (size_t offset = 0; offset < cube.Texels.size(); offset += sizeof(half))
					std::memcpy(cube.Texels.data() + offset, &half, sizeof(half));
				return cube;
			};
			EnvironmentData environment;
			environment.Skybox = fill(4, 3);
			environment.Specular = fill(EnvironmentData::SpecularFaceSize, EnvironmentData::SpecularMipCount);
			for (size_t index = 0; index < environment.IrradianceSH9.size(); ++index)
				environment.IrradianceSH9[index] = glm::vec3(0.25f * static_cast<float>(index), 0.5f, 1.0f);
			return environment;
		}

		// M18's milestone review: a baker whose device the test loses and recovers. While Lost, every bake fails with Gpu, as
		// EnvironmentBaker's creations fail on a lost device, and IsDeviceLost answers true; otherwise it bakes
		// MakeBakedEnvironment. Counts its bakes.
		class LosableBaker final : public IEnvironmentBaker
		{
		public:
			Result<EnvironmentData> Bake(const EnvironmentBakeInput& /*input*/) override
			{
				++Bakes;
				if (Lost)
					return MakeError(ErrorCode::Gpu, "the bake's command list cannot be created: the GPU device is lost");
				return MakeBakedEnvironment(0x3C00);
			}

			[[nodiscard]] bool IsDeviceLost() const override { return Lost; }
		public:
			bool Lost = false;
			uint32_t Bakes = 0;
		};

		// The cache key (§7.5) the manager gives an environment source of `bytes` with the default settings.
		uint64_t ComputeEnvironmentKey(Test::AssetTestFixture& fixture, std::span<const std::byte> bytes)
		{
			const Result<VariantValue> settings = fixture.GetManager().MergeImportSettings(EnvironmentImporter::Id, VariantValue(), Json::object());
			REQUIRE_MESSAGE(settings.has_value(), settings.error().ToString());
			return AssetCache::ComputeKey(bytes, EnvironmentImporter::Id, EnvironmentImporter::Version, settings->Get(), EngineCookVersion);
		}

		// Stores `environment` cooked as the bake of source `source` under `key` in the cache at `root` ("cache://" or
		// "enginecache://"), as a GPU editor's import or engine bake leaves it.
		void StoreEnvironmentBake(Test::AssetTestFixture& fixture, std::string_view root, AssetHandle source, uint64_t key, const EnvironmentData& environment)
		{
			AssetCache cache(fixture.GetVfs(), Test::ParseVfsPath(root));
			CachedImport bake;
			bake.Import.Artifacts.push_back(ImportedArtifact{
				.Handle = source,
				.Type = AssetType::Environment,
				.SubAssetKey = {},
				.Cooked = CookEnvironment(environment, EnvironmentImporter::Version),
			});
			const Status stored = cache.Store(source, key, bake);
			REQUIRE_MESSAGE(stored.has_value(), stored.error().ToString());
		}

	}

	TEST_SUITE("AssetPipeline")
	{
		TEST_CASE("EditorAssetManager: opening a project writes a meta for every new source")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Textures/Wood.png", Test::MakeTestPng(8, 8));
			fixture.WriteProjectText("Assets/Readme.txt", "ignored");
			const AssetRefreshReport report = fixture.OpenProject(false);
			REQUIRE(report.CreatedMetas == std::vector<VfsPath>{ fixture.ProjectPath("Assets/Textures/Wood.png.meta") });
			CHECK(report.Added.size() == 1);
			Result<AssetMetadata> meta = ParseAssetMetadata(AsStringView(fixture.ReadProjectFile("Assets/Textures/Wood.png.meta")));
			REQUIRE_MESSAGE(meta.has_value(), meta.error().ToString());
			CHECK(meta->Importer == "Texture");
			CHECK(meta->Type == AssetType::Texture);
			CHECK(fixture.GetManager().Resolve("Assets/Textures/Wood.png") == meta->Handle);
			CHECK(fixture.GetManager().GetAssetType(meta->Handle) == AssetType::Texture);
			CHECK(fixture.GetManager().GetReferencePath(meta->Handle) == "Assets/Textures/Wood.png");
			// Opening again finds the meta: nothing new is written.
			fixture.GetManager().CloseProject();
			CHECK(fixture.OpenProject(false).CreatedMetas.empty());
		}

		TEST_CASE("EditorAssetManager: a loaded asset comes from the cache the second time")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Wood.png", Test::MakeTestPng(8, 8));
			fixture.OpenProject(false);
			const std::optional<AssetHandle> handle = fixture.GetManager().Resolve("Assets/Wood.png");
			REQUIRE(handle.has_value());

			Result<AssetRef<Asset>> first = fixture.GetManager().Load(*handle);
			REQUIRE_MESSAGE(first.has_value(), first.error().ToString());
			CHECK(fixture.GetManager().GetState(*handle) == AssetState::Loaded);
			CHECK(fixture.GetManager().GetVersion(*handle) == 1);
			const AssetRef<TextureData> texture = AssetCast<TextureData>(*first);
			REQUIRE(texture != nullptr);
			CHECK(texture->Width == 8);
			CHECK(texture->Mips.size() == 4);

			// A second manager over the same mounts reads the cooked bytes without importing.
			fixture.GetManager().CloseProject();
			fixture.OpenProject(false);
			Result<AssetImportOutcome> reimport = fixture.GetManager().Reimport(*handle);
			REQUIRE(reimport.has_value());
			CHECK_FALSE(reimport->FromCache);
			Result<AssetRef<Asset>> second = fixture.GetManager().Load(*handle);
			REQUIRE(second.has_value());
			CHECK(AssetCast<TextureData>(*second)->Pixels == texture->Pixels);
		}

		// ADR 0022 decision 5 (stream A): every successful Load of a registered asset notifies the load observer, an asset
		// already loaded included; built-ins and failures never do.
		TEST_CASE("EditorAssetManager: the load observer sees each successful load of a registered asset")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Wood.png", Test::MakeTestPng(8, 8));
			fixture.OpenProject(false);
			const std::optional<AssetHandle> handle = fixture.GetManager().Resolve("Assets/Wood.png");
			REQUIRE(handle.has_value());
			std::vector<AssetHandle> seen;
			fixture.GetManager().SetLoadObserver([&seen](AssetHandle loaded)
			{
				seen.push_back(loaded);
			});
			REQUIRE(fixture.GetManager().Load(*handle).has_value());
			REQUIRE(fixture.GetManager().Load(*handle).has_value());
			REQUIRE(fixture.GetManager().Load(BuiltinAssetHandles::CubeMesh).has_value());
			CHECK_FALSE(fixture.GetManager().Load(AssetHandle(0x0bad0bad0bad0badull)).has_value());
			fixture.GetManager().SetLoadObserver({});
			REQUIRE(fixture.GetManager().Load(*handle).has_value());
			CHECK(seen == std::vector<AssetHandle>{ *handle, *handle });
		}

		// Docs/Decisions/0030-m19-contract.md decision 2 (the replay start fingerprint): an asset's cooked hash is the XXH64 of
		// the cooked artifact in its cache entry, the bytes an export packs. A source nothing has loaded is cooked first, as
		// Load does, without counting as a load; a changed source changes it. A procedural built-in, a dependency file and the
		// null handle have no artifact (InvalidArgument), an unknown handle names none (NotFound), and a source whose import
		// failed returns that failure.
		TEST_CASE("EditorAssetManager: the cooked hash of an asset is the XXH64 of its cooked artifact")
		{
			// The broken texture fails its import when the refresh below or GetCookedHash first imports it.
			Test::ExpectLog failure(LogLevel::Error, "Assets/Broken.png");
			Test::AssetTestFixture fixture;
			const Buffer wood = Test::MakeTestPng(4, 4, 1);
			fixture.WriteProjectFile("Assets/Wood.png", wood);
			fixture.WriteProjectText("Assets/Broken.png", "not a png");
			const AssetHandle owner(0x3000000000000001ull);
			const AssetHandle dependency(0x3000000000000002ull);
			fixture.WriteProjectText("Assets/Data.bin", "data");
			fixture.WriteProjectText("Assets/Data.bin.meta", SerializeAssetMetadata(MakeDependencyMetadata(dependency, owner)));
			fixture.OpenProject(false);
			const AssetHandle handle = fixture.GetManager().Resolve("Assets/Wood.png").value_or(AssetHandle());
			REQUIRE(handle.IsValid());
			std::vector<AssetHandle> seen;
			fixture.GetManager().SetLoadObserver([&seen](AssetHandle loaded)
			{
				seen.push_back(loaded);
			});

			const Result<uint64_t> hash = fixture.GetManager().GetCookedHash(handle);
			REQUIRE_MESSAGE(hash.has_value(), hash.error().ToString());
			CHECK(seen.empty());
			const Result<VariantValue> settings = fixture.GetManager().MergeImportSettings(TextureImporter::Id, VariantValue(), Json::object());
			REQUIRE(settings.has_value());
			const uint64_t key = AssetCache::ComputeKey(wood, TextureImporter::Id, TextureImporter::Version, settings->Get(), EngineCookVersion);
			const AssetCache cache(fixture.GetVfs(), Test::ParseVfsPath("cache://"));
			const Result<std::optional<Buffer>> artifact = cache.ReadArtifact(handle, key);
			REQUIRE_MESSAGE(artifact.has_value(), artifact.error().ToString());
			REQUIRE(artifact->has_value());
			CHECK(*hash == XXH64(**artifact));
			// Loaded or not, the same artifact gives the same hash; a changed source another one.
			REQUIRE(fixture.GetManager().Load(handle).has_value());
			CHECK(fixture.GetManager().GetCookedHash(handle).value_or(0) == *hash);
			fixture.WriteProjectFile("Assets/Wood.png", Test::MakeTestPng(4, 4, 2));
			REQUIRE(fixture.GetManager().Refresh().has_value());
			const Result<uint64_t> changed = fixture.GetManager().GetCookedHash(handle);
			REQUIRE(changed.has_value());
			CHECK(*changed != *hash);

			for (const AssetHandle without : { AssetHandle(), BuiltinAssetHandles::CubeMesh, dependency })
			{
				const Result<uint64_t> none = fixture.GetManager().GetCookedHash(without);
				REQUIRE_FALSE(none.has_value());
				CHECK(none.error().GetCode() == ErrorCode::InvalidArgument);
			}
			const Result<uint64_t> unknown = fixture.GetManager().GetCookedHash(AssetHandle(0x0bad0bad0bad0badull));
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetCode() == ErrorCode::NotFound);

			const AssetHandle broken = fixture.GetManager().Resolve("Assets/Broken.png").value_or(AssetHandle());
			REQUIRE(broken.IsValid());
			const Result<uint64_t> failed = fixture.GetManager().GetCookedHash(broken);
			REQUIRE_FALSE(failed.has_value());
			CHECK(failed.error().ToString().find("Assets/Broken.png") != std::string::npos);
		}

		// M53 (Docs/Decisions/0072-m53-fonts-from-text.md decisions 3E and 3I; Roadmap M53's acceptance): a font that gathers
		// its characters from a string table reads the table's source through its import, so a refresh after the table
		// changes reimports the font, whose published artifact (GetCookedSize, FindPublished) then holds the new character.
		TEST_CASE("EditorAssetManager: editing a string table reimports the fonts baked from it")
		{
			Test::AssetTestFixture fixture;
			const AssetHandle tableHandle(0x5D1A000000000010ull);
			const AssetHandle fontHandle(0x5D1A000000000011ull);
			const auto tableText = [](std::string_view hebrew)
			{
				return std::format(R"({{"Format": "StringTable", "Version": 1, "Locales": ["en", "he"], "Entries": [{{"Key": "Title", "Values": {{"en": "Title", "he": "{}"}}}}]}})",
					hebrew);
			};
			fixture.WriteProjectText("Assets/Text/Menu.stringtable", tableText("\xD7\x90")); // alef
			AssetMetadata table;
			table.Handle = tableHandle;
			table.Type = AssetType::StringTable;
			table.Importer = std::string(StringTableImporter::Id);
			fixture.WriteProjectText("Assets/Text/Menu.stringtable.meta", SerializeAssetMetadata(table));
			Result<Buffer> hebrew = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Fonts") / "NotoSansHebrew-Regular.ttf");
			REQUIRE_MESSAGE(hebrew.has_value(), hebrew.error().ToString());
			fixture.WriteProjectFile("Assets/Fonts/NotoSansHebrew-Regular.ttf", *hebrew);
			Json patch = Json::object();
			patch["StringTables"] = Json::array({ std::format("{}", tableHandle) });
			patch["Locales"] = Json::array({ "he" });
			const Result<VariantValue> settings = fixture.GetManager().MergeImportSettings(FontImporter::Id, VariantValue(), patch);
			REQUIRE_MESSAGE(settings.has_value(), settings.error().ToString());
			AssetMetadata font;
			font.Handle = fontHandle;
			font.Type = AssetType::Font;
			font.Importer = std::string(FontImporter::Id);
			font.ImporterVersion = FontImporter::Version;
			font.Settings = *settings;
			fixture.WriteProjectText("Assets/Fonts/NotoSansHebrew-Regular.ttf.meta", SerializeAssetMetadata(font));
			fixture.OpenProject(false);

			// Nothing is published before the font's first load, and the table is never imported by the font's import.
			CHECK(fixture.GetManager().GetCookedSize(fontHandle) == 0u);
			CHECK(fixture.GetManager().FindPublished(fontHandle) == nullptr);
			const Result<AssetRef<Asset>> first = fixture.GetManager().Load(fontHandle);
			REQUIRE_MESSAGE(first.has_value(), first.error().ToString());
			const AssetRef<FontData> before = AssetCast<FontData>(*first);
			REQUIRE(before != nullptr);
			CHECK(FindGlyph(*before, 0x05D0) != nullptr);
			CHECK(FindGlyph(*before, 0x05D1) == nullptr);
			CHECK(fixture.GetManager().GetVersion(fontHandle) == 1);
			const uint64_t firstSize = fixture.GetManager().GetCookedSize(fontHandle);
			CHECK(firstSize > 0u);
			CHECK(fixture.GetManager().FindPublished(fontHandle) == *first);
			CHECK(fixture.GetManager().GetCookedSize(tableHandle) == 0u);

			// The table gains bet: the refresh reimports the font, which now draws it.
			fixture.WriteProjectText("Assets/Text/Menu.stringtable", tableText("\xD7\x90\xD7\x91"));
			const Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
			REQUIRE_MESSAGE(refreshed.has_value(), refreshed.error().ToString());
			CHECK(std::ranges::find(refreshed->Changed, fontHandle) != refreshed->Changed.end());
			CHECK(fixture.GetManager().GetVersion(fontHandle) == 2);
			const Result<AssetRef<Asset>> second = fixture.GetManager().Load(fontHandle);
			REQUIRE_MESSAGE(second.has_value(), second.error().ToString());
			const AssetRef<FontData> after = AssetCast<FontData>(*second);
			REQUIRE(after != nullptr);
			CHECK(FindGlyph(*after, 0x05D1) != nullptr);
			CHECK(fixture.GetManager().GetCookedSize(fontHandle) > firstSize);
			// An unchanged table reimports nothing.
			const Result<AssetRefreshReport> again = fixture.GetManager().Refresh();
			REQUIRE(again.has_value());
			CHECK(again->Changed.empty());

			// A write through the manager's own writer (asset.setProperties' path) reimports the font on a job, published at a
			// later frame: gimel is baked.
			AssetWriter& writer = fixture.GetManager().GetWriter();
			const std::string third = tableText("\xD7\x90\xD7\x91\xD7\x92");
			REQUIRE(writer.Write(fixture.ProjectPath("Assets/Text/Menu.stringtable"), AsBytes(third)).has_value());
			fixture.GetManager().WaitIdle();
			RunFrame(fixture, 0.0);
			CHECK(fixture.GetManager().GetVersion(fontHandle) == 3);
			const Result<AssetRef<Asset>> written = fixture.GetManager().Load(fontHandle);
			REQUIRE_MESSAGE(written.has_value(), written.error().ToString());
			const AssetRef<FontData> withGimel = AssetCast<FontData>(*written);
			REQUIRE(withGimel != nullptr);
			CHECK(FindGlyph(*withGimel, 0x05D2) != nullptr);
			const uint64_t lastGoodSize = fixture.GetManager().GetCookedSize(fontHandle);

			// asset.delete's trash move: the next refresh reimports the font, which fails naming the table, and keeps its last
			// good artifact.
			const Test::ExpectLog failed(LogLevel::Error, "ASSET_IMPORT_FAILED");
			REQUIRE(writer.Move(fixture.ProjectPath("Assets/Text/Menu.stringtable"), fixture.ProjectPath("Library/Trash/1/Assets/Text/Menu.stringtable")).has_value());
			REQUIRE(writer.Move(fixture.ProjectPath("Assets/Text/Menu.stringtable.meta"), fixture.ProjectPath("Library/Trash/1/Assets/Text/Menu.stringtable.meta")).has_value());
			const Result<AssetRefreshReport> deleted = fixture.GetManager().Refresh();
			REQUIRE_MESSAGE(deleted.has_value(), deleted.error().ToString());
			const bool reported = std::ranges::any_of(deleted->Diagnostics, [fontHandle, tableHandle](const AssetDiagnostic& diagnostic)
			{
				return diagnostic.Asset == fontHandle && diagnostic.Code == "ASSET_IMPORT_FAILED" && diagnostic.Message.contains(tableHandle.ToString());
			});
			CHECK(reported);
			CHECK(fixture.GetManager().GetCookedSize(fontHandle) == lastGoodSize);
			CHECK(fixture.GetManager().FindPublished(fontHandle) == *written);
		}

		TEST_CASE("EditorAssetManager: refresh reimports a changed source and bumps its version")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Wood.png", Test::MakeTestPng(4, 4, 1));
			fixture.OpenProject(false);
			const AssetHandle handle = fixture.GetManager().Resolve("Assets/Wood.png").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(handle).has_value());
			CHECK(fixture.GetManager().GetVersion(handle) == 1);

			fixture.WriteProjectFile("Assets/Wood.png", Test::MakeTestPng(4, 4, 2));
			Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
			REQUIRE_MESSAGE(refreshed.has_value(), refreshed.error().ToString());
			CHECK(refreshed->Changed == std::vector<AssetHandle>{ handle });
			CHECK(fixture.GetManager().GetVersion(handle) == 2);
			// Nothing changed since: a second refresh reimports nothing.
			Result<AssetRefreshReport> again = fixture.GetManager().Refresh();
			REQUIRE(again.has_value());
			CHECK(again->Changed.empty());
		}

		TEST_CASE("EditorAssetManager: built-ins resolve by engine path and serve placeholders")
		{
			Test::AssetTestFixture fixture;
			CHECK(fixture.GetManager().Resolve("engine://Meshes/Cube") == BuiltinAssetHandles::CubeMesh);
			CHECK(fixture.GetManager().GetAssetType(BuiltinAssetHandles::ErrorMaterial) == AssetType::Material);
			CHECK(fixture.GetManager().GetReferencePath(BuiltinAssetHandles::CubeMesh) == "engine://Meshes/Cube");
			Result<AssetRef<Asset>> cube = fixture.GetManager().Load(BuiltinAssetHandles::CubeMesh);
			REQUIRE_MESSAGE(cube.has_value(), cube.error().ToString());
			CHECK(AssetCast<MeshData>(*cube) != nullptr);
			CHECK(fixture.GetManager().GetMetadata(BuiltinAssetHandles::CubeMesh) == nullptr);
		}

		TEST_CASE("EditorAssetManager: a dependency handle cannot be loaded")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectText("Assets/Data.bin", "data");
			const AssetHandle owner(0x3000000000000001ull);
			const AssetHandle dependency(0x3000000000000002ull);
			fixture.WriteProjectText("Assets/Data.bin.meta", SerializeAssetMetadata(MakeDependencyMetadata(dependency, owner)));
			fixture.OpenProject(false);
			Result<AssetRef<Asset>> loaded = fixture.GetManager().Load(dependency);
			REQUIRE_FALSE(loaded.has_value());
			CHECK(loaded.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(fixture.GetManager().GetAssetType(dependency) == AssetType::None);
		}

		TEST_CASE("EditorAssetManager: a dry run leaves the registry as it was")
		{
			Test::AssetTestFixture fixture;
			fixture.OpenProject(false);
			const size_t before = fixture.GetManager().GetRegistry().GetRecordCount();
			fixture.GetManager().BeginDryRun();
			CHECK(fixture.GetManager().IsDryRun());
			CHECK(fixture.GetManager().GetWriter().IsDryRun());
			MaterialData material;
			material.Roughness = 0.2f;
			Result<std::string> text = MaterialToText(material, fixture.GetRegistry());
			REQUIRE(text.has_value());
			Result<AssetMetadata> meta = fixture.GetManager().CreateMetadata(fixture.ProjectPath("Assets/Red.material"));
			REQUIRE(meta.has_value());
			REQUIRE(fixture.GetManager().GetWriter().Write(fixture.ProjectPath("Assets/Red.material"), AsBytes(*text)).has_value());
			REQUIRE(fixture.GetManager().GetWriter().Write(fixture.ProjectPath("Assets/Red.material.meta"), AsBytes(SerializeAssetMetadata(*meta))).has_value());
			CHECK(fixture.GetManager().GetRegistry().GetRecordCount() == before + 1);
			fixture.GetManager().EndDryRun();
			CHECK_FALSE(fixture.GetManager().IsDryRun());
			CHECK(fixture.GetManager().GetRegistry().GetRecordCount() == before);
		}

		TEST_CASE("EditorAssetManager: import settings merge over the importer's defaults")
		{
			Test::AssetTestFixture fixture;
			Json patch = Json::object();
			patch["Usage"] = "NormalMap";
			Result<VariantValue> merged = fixture.GetManager().MergeImportSettings("Texture", VariantValue(), patch);
			REQUIRE_MESSAGE(merged.has_value(), merged.error().ToString());
			Json settings = merged->Get();
			CHECK(settings["Usage"] == Json("NormalMap"));
			CHECK(settings["GenerateMips"] == Json(true));
			Json invalid = Json::object();
			invalid["Usage"] = "Sometimes";
			Result<VariantValue> rejected = fixture.GetManager().MergeImportSettings("Texture", VariantValue(), invalid);
			REQUIRE_FALSE(rejected.has_value());
			CHECK(rejected.error().GetCode() == ErrorCode::Validation);
			CHECK_FALSE(fixture.GetManager().MergeImportSettings("Material", VariantValue(), patch).has_value());
		}

		TEST_CASE("EditorAssetManager: a glTF's referenced image becomes a dependency whatever order it arrives in")
		{
			// One batch at open: the glTF and the files it references arrive together.
			{
				Test::AssetTestFixture fixture;
				CopyGltfFixtures(fixture, { "Textured.gltf", "Textured.bin", "Textures/Checker.png" });
				fixture.OpenProject(false);
				CHECK(ReadMetaType(fixture, "Assets/Models/Textured.bin.meta") == "Dependency");
				CHECK(ReadMetaType(fixture, "Assets/Models/Textures/Checker.png.meta") == "Dependency");
				CHECK(ReadMetaType(fixture, "Assets/Models/Textured.gltf.meta") == "Prefab");
			}

			// One poll: "Textured.gltf" sorts before "Textures/Checker.png" in the batch; the closure is resolved before any
			// meta is written, and the glTF's import sees the image's dependency meta (a texture sub-asset, not a reuse).
			{
				Test::AssetTestFixture fixture;
				fixture.OpenProject(true);
				RunFrame(fixture, 0.0);
				CopyGltfFixtures(fixture, { "Textured.gltf", "Textured.bin", "Textures/Checker.png" });
				for (double seconds = 0.5; seconds <= 2.0; seconds += 0.5)
					RunFrame(fixture, seconds);
				fixture.GetManager().WaitIdle();
				CHECK(ReadMetaType(fixture, "Assets/Models/Textures/Checker.png.meta") == "Dependency");
				const AssetHandle gltf = fixture.GetManager().Resolve("Assets/Models/Textured.gltf").value_or(AssetHandle());
				REQUIRE(fixture.GetManager().Load(gltf).has_value());
				REQUIRE(fixture.GetManager().GetMetadata(gltf) != nullptr);
				CHECK(HasTextureSubAsset(*fixture.GetManager().GetMetadata(gltf)));
			}

			// The image in an earlier batch than the glTF: it keeps its own Texture meta (never converted), and the glTF reuses
			// that standalone texture by handle, also after the project is opened again (its manifest stays current).
			{
				Test::AssetTestFixture fixture;
				CopyGltfFixtures(fixture, { "Textures/Checker.png" });
				fixture.OpenProject(false);
				CHECK(ReadMetaType(fixture, "Assets/Models/Textures/Checker.png.meta") == "Texture");
				const AssetHandle checker = fixture.GetManager().Resolve("Assets/Models/Textures/Checker.png").value_or(AssetHandle());
				CopyGltfFixtures(fixture, { "Textured.gltf", "Textured.bin" });
				REQUIRE(fixture.GetManager().Refresh().has_value());
				CHECK(ReadMetaType(fixture, "Assets/Models/Textures/Checker.png.meta") == "Texture");
				const AssetHandle gltf = fixture.GetManager().Resolve("Assets/Models/Textured.gltf").value_or(AssetHandle());
				REQUIRE(fixture.GetManager().Load(gltf).has_value());
				CHECK_FALSE(HasTextureSubAsset(*fixture.GetManager().GetMetadata(gltf)));
				CHECK(fixture.GetManager().GetPathDependents(checker) == std::vector<AssetHandle>{ gltf });
				const std::vector<SubAssetEntry> subAssets = fixture.GetManager().GetMetadata(gltf)->SubAssets;
				fixture.GetManager().CloseProject();
				fixture.OpenProject(false);
				REQUIRE(fixture.GetManager().Load(gltf).has_value());
				CHECK(fixture.GetManager().GetMetadata(gltf)->SubAssets == subAssets);
			}
		}

		TEST_CASE("EditorAssetManager: an import served from the cache is not stale at the next refresh")
		{
			// The glTF's lookup of its image found a dependency meta, whose owner the cache manifest does not record. A cache
			// hit must still read like the import that stored it, or every refresh would take it for changed and reimport it.
			Test::AssetTestFixture fixture;
			CopyGltfFixtures(fixture, { "Textured.gltf", "Textured.bin", "Textures/Checker.png" });
			fixture.OpenProject(false);
			REQUIRE(ReadMetaType(fixture, "Assets/Models/Textures/Checker.png.meta") == "Dependency");
			const AssetHandle gltf = fixture.GetManager().Resolve("Assets/Models/Textured.gltf").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(gltf).has_value());

			fixture.GetManager().CloseProject();
			fixture.OpenProject(false);
			REQUIRE(fixture.GetManager().Load(gltf).has_value()); // the cache entry the first session stored
			for (int refresh = 0; refresh < 2; ++refresh)
			{
				CAPTURE(refresh);
				Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
				REQUIRE_MESSAGE(refreshed.has_value(), refreshed.error().ToString());
				CHECK(refreshed->Changed.empty());
			}
		}

		TEST_CASE("EditorAssetManager: a file that is already another glTF's dependency fails the second import")
		{
			Test::AssetTestFixture fixture;
			CopyGltfFixtures(fixture, { "Textured.gltf", "Textured.bin", "Textures/Checker.png" });
			fixture.OpenProject(false);
			const AssetHandle owner = fixture.GetManager().Resolve("Assets/Models/Textured.gltf").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(owner).has_value());

			// A second glTF (an LOD export, say) that reads the same buffer and image: a dependency has one owner, so moving or
			// trashing the first glTF could otherwise take the files away from the second.
			fixture.WriteProjectFile("Assets/Models/TexturedLod.gltf", fixture.ReadProjectFile("Assets/Models/Textured.gltf"));
			// The refresh imports the new source, so it reports the failure; the load returns the remembered failure.
			Test::ExpectLog failure(LogLevel::Error, "Assets/Models/TexturedLod.gltf");
			const Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
			REQUIRE(refreshed.has_value());
			const AssetHandle lod = fixture.GetManager().Resolve("Assets/Models/TexturedLod.gltf").value_or(AssetHandle());
			REQUIRE(lod.IsValid());
			CHECK(std::ranges::any_of(refreshed->Diagnostics, [lod](const AssetDiagnostic& diagnostic)
			{
				return diagnostic.Asset == lod && diagnostic.Code == AssetImportFailedCode;
			}));
			Result<AssetRef<Asset>> loaded = fixture.GetManager().Load(lod);
			REQUIRE_FALSE(loaded.has_value());
			CHECK(loaded.error().GetCode() == ErrorCode::ImportFailed);
			CHECK(loaded.error().ToString().find("Assets/Models/Textured.gltf") != std::string::npos);
			CHECK(fixture.GetManager().HasErrorDiagnostics());
			// The first glTF keeps its files.
			Result<AssetMetadata> bufferMeta = ParseAssetMetadata(AsStringView(fixture.ReadProjectFile("Assets/Models/Textured.bin.meta")));
			REQUIRE(bufferMeta.has_value());
			CHECK(bufferMeta->Owner == owner);
		}

		TEST_CASE("EditorAssetManager: a missing reference's diagnostic clears when the asset comes back")
		{
			Test::AssetTestFixture fixture;
			fixture.WriteProjectText("Assets/Red.material", R"({"Format": "Material", "Version": 1})");
			fixture.OpenProject(false);
			const AssetHandle red = fixture.GetManager().Resolve("Assets/Red.material").value_or(AssetHandle());
			REQUIRE(red.IsValid());
			const AssetRef<MaterialData> placeholder = AssetCast<MaterialData>(fixture.GetManager().GetPlaceholder(AssetType::Material));

			// asset.delete moves the pair into the trash; a scene still uses the material.
			AssetWriter& writer = fixture.GetManager().GetWriter();
			REQUIRE(writer.Move(fixture.ProjectPath("Assets/Red.material"), fixture.ProjectPath("Library/Trash/1/Assets/Red.material")).has_value());
			REQUIRE(writer.Move(fixture.ProjectPath("Assets/Red.material.meta"), fixture.ProjectPath("Library/Trash/1/Assets/Red.material.meta")).has_value());
			{
				Test::ExpectLog missing(LogLevel::Error, red.ToString());
				CHECK(fixture.GetManager().GetOrPlaceholder<MaterialData>(red) == placeholder);
			}
			CHECK(CountDiagnostics(fixture.GetManager(), AssetMissingCode, red) == 1);
			// A reference diagnostic does not gate play or export by itself (ProjectValidator checks current references).
			CHECK_FALSE(fixture.GetManager().HasErrorDiagnostics());

			// edit.undo moves the pair back: the handle is registered again and the diagnostic goes.
			REQUIRE(writer.Move(fixture.ProjectPath("Library/Trash/1/Assets/Red.material.meta"), fixture.ProjectPath("Assets/Red.material.meta")).has_value());
			REQUIRE(writer.Move(fixture.ProjectPath("Library/Trash/1/Assets/Red.material"), fixture.ProjectPath("Assets/Red.material")).has_value());
			CHECK(CountDiagnostics(fixture.GetManager(), AssetMissingCode, red) == 0);
			CHECK(fixture.GetManager().GetOrPlaceholder<MaterialData>(red) != placeholder);
			CHECK_FALSE(fixture.GetManager().HasErrorDiagnostics());
		}

		TEST_CASE("EditorAssetManager: a failed import is not retried until its source changes")
		{
			uint32_t importCount = 0;
			Test::AssetTestFixture fixture;
			fixture.GetImporters().Register(CreateScope<CountingTextureImporter>(importCount));
			fixture.WriteProjectText("Assets/Broken.counted", "not a png");
			fixture.OpenProject(false);
			const AssetHandle broken = fixture.GetManager().Resolve("Assets/Broken.counted").value_or(AssetHandle());
			REQUIRE(broken.IsValid());
			{
				Test::ExpectLog failure(LogLevel::Error, "Assets/Broken.counted");
				Result<AssetRef<Asset>> first = fixture.GetManager().Load(broken);
				REQUIRE_FALSE(first.has_value());
				Result<AssetRef<Asset>> second = fixture.GetManager().Load(broken);
				REQUIRE_FALSE(second.has_value());
				CHECK(second.error().GetCode() == first.error().GetCode());
				for (int use = 0; use < 3; ++use)
					CHECK(fixture.GetManager().GetOrPlaceholder<TextureData>(broken) != nullptr);
			}
			// Imported once: every later call got the recorded error.
			CHECK(importCount == 1);
			CHECK(fixture.GetManager().GetState(broken) == AssetState::Failed);

			// A changed source is imported again, and the failure's diagnostic goes.
			fixture.WriteProjectFile("Assets/Broken.counted", Test::MakeTestPng(2, 2));
			REQUIRE(fixture.GetManager().Refresh().has_value());
			REQUIRE(fixture.GetManager().Load(broken).has_value());
			CHECK(importCount == 2);
			CHECK(fixture.GetManager().GetState(broken) == AssetState::Loaded);
			CHECK(CountDiagnostics(fixture.GetManager(), AssetImportFailedCode, broken) == 0);
		}

		TEST_CASE("EditorAssetManager: a batch gives the files a new source references dependency metas")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			// "Kit.pack" sorts before "Kit/B.leaf", which it references: the closure is resolved before any meta is written.
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Kit/A.bin", "Kit/B.leaf"]})");
			fixture.WriteProjectText("Assets/Kit/A.bin", "aaaa");
			fixture.WriteProjectText("Assets/Kit/B.leaf", MakeLeafText(7));
			fixture.WriteProjectText("Assets/Loose.leaf", MakeLeafText(3));
			const AssetRefreshReport report = fixture.OpenProject(false);
			CHECK(report.CreatedMetas == std::vector<VfsPath>{ fixture.ProjectPath("Assets/Kit.pack.meta"), fixture.ProjectPath("Assets/Kit/A.bin.meta"), fixture.ProjectPath("Assets/Kit/B.leaf.meta"), fixture.ProjectPath("Assets/Loose.leaf.meta") });
			const AssetHandle pack = fixture.GetManager().Resolve("Assets/Kit.pack").value_or(AssetHandle());
			REQUIRE(pack.IsValid());
			CHECK(ReadMetaType(fixture, "Assets/Kit/A.bin.meta") == "Dependency");
			CHECK(ReadMetaType(fixture, "Assets/Kit/B.leaf.meta") == "Dependency");
			CHECK(ReadMetaType(fixture, "Assets/Loose.leaf.meta") == "Prefab");
			CHECK(fixture.GetManager().GetRegistry().GetDependencyRecords(pack).size() == 2);
			// Nothing is imported until loaded.
			CHECK(counts.IsEmpty());

			// The import turns each dependency into a sub-asset, which the .meta now lists.
			Result<AssetRef<Asset>> loaded = fixture.GetManager().Load(pack);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetMetadata* metadata = fixture.GetManager().GetMetadata(pack);
			REQUIRE(metadata != nullptr);
			REQUIRE(metadata->SubAssets.size() == 2);
			CHECK(metadata->SubAssets[0].Key == "file:0");
			const std::vector<SubAssetEntry> subAssets = metadata->SubAssets;
			Result<AssetMetadata> written = ParseAssetMetadata(AsStringView(fixture.ReadProjectFile("Assets/Kit.pack.meta")));
			REQUIRE(written.has_value());
			CHECK(written->SubAssets == subAssets);
			const AssetHandle subAsset = subAssets[1].Handle;
			CHECK(fixture.GetManager().GetState(subAsset) == AssetState::Loaded);
			CHECK(fixture.GetManager().GetReferencePath(subAsset) == "Assets/Kit.pack#file:1");
			CHECK(fixture.GetManager().Resolve("Assets/Kit.pack#file:1") == subAsset);
			CHECK(fixture.GetManager().GetAssetType(subAsset) == AssetType::Prefab);
			CHECK(fixture.GetManager().GetVersion(subAsset) == 1);

			// A reimport keeps every handle and publishes nothing new when nothing changed.
			Result<AssetImportOutcome> reimported = fixture.GetManager().Reimport(pack);
			REQUIRE_MESSAGE(reimported.has_value(), reimported.error().ToString());
			CHECK_FALSE(reimported->FromCache);
			CHECK(reimported->SubAssets == subAssets);
			CHECK(fixture.GetManager().GetVersion(subAsset) == 1);
			CHECK(counts.Get("project://Assets/Kit.pack") == 2);
		}

		TEST_CASE("EditorAssetManager: a standalone asset a pack references keeps its meta and is reused by handle")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/Kit/B.leaf", MakeLeafText(7));
			fixture.OpenProject(false);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/Kit/B.leaf").value_or(AssetHandle());
			REQUIRE(leaf.IsValid());

			// The pack arrives in a later batch: its closure names the leaf, which already has a meta and is never converted.
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Kit/B.leaf"]})");
			Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
			REQUIRE_MESSAGE(refreshed.has_value(), refreshed.error().ToString());
			CHECK(refreshed->CreatedMetas == std::vector<VfsPath>{ fixture.ProjectPath("Assets/Kit.pack.meta") });
			CHECK(ReadMetaType(fixture, "Assets/Kit/B.leaf.meta") == "Prefab");
			const AssetHandle pack = fixture.GetManager().Resolve("Assets/Kit.pack").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(pack).has_value());
			CHECK(fixture.GetManager().GetMetadata(pack)->SubAssets.empty());
			CHECK(fixture.GetManager().GetPathDependents(leaf) == std::vector<AssetHandle>{ pack });
			CHECK(fixture.GetManager().GetDependencyGraph().GetDependencies(pack) == std::vector<AssetHandle>{ leaf });

			// The leaf changes: it and the pack that references it are reimported.
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			fixture.WriteProjectText("Assets/Kit/B.leaf", MakeLeafText(8));
			Result<AssetRefreshReport> changed = fixture.GetManager().Refresh();
			REQUIRE_MESSAGE(changed.has_value(), changed.error().ToString());
			std::vector<AssetHandle> expected = { leaf, pack };
			std::ranges::sort(expected);
			CHECK(changed->Changed == expected);
			CHECK(ReadLeafValue(fixture.GetManager().Load(leaf).value_or(nullptr)) == 8);
			CHECK(fixture.GetManager().GetVersion(leaf) == 2);
			// The pack's own artifact did not change, so its version stays.
			CHECK(fixture.GetManager().GetVersion(pack) == 1);
		}

		TEST_CASE("EditorAssetManager: a pack that reads another pack's dependency fails, naming the owner")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Shared.bin"]})");
			fixture.WriteProjectText("Assets/Shared.bin", "shared");
			fixture.OpenProject(false);
			const AssetHandle owner = fixture.GetManager().Resolve("Assets/Kit.pack").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(owner).has_value());

			fixture.WriteProjectText("Assets/Copy.pack", R"({"Files": ["Shared.bin"]})");
			AssetHandle copy;
			{
				// The refresh imports the new source and reports the failure once; the load returns the remembered failure.
				Test::ExpectLog failure(LogLevel::Error, "Assets/Copy.pack");
				REQUIRE(fixture.GetManager().Refresh().has_value());
				copy = fixture.GetManager().Resolve("Assets/Copy.pack").value_or(AssetHandle());
				REQUIRE(copy.IsValid());
				Result<AssetRef<Asset>> loaded = fixture.GetManager().Load(copy);
				REQUIRE_FALSE(loaded.has_value());
				CHECK(loaded.error().GetCode() == ErrorCode::ImportFailed);
				CHECK(loaded.error().ToString().find("'Assets/Kit.pack'") != std::string::npos);
				CHECK(loaded.error().GetHint().find("own copy") != std::string::npos);
			}
			CHECK(fixture.GetManager().GetState(copy) == AssetState::Failed);
			CHECK(CountDiagnostics(fixture.GetManager(), AssetImportFailedCode, copy) == 1);
			CHECK(fixture.GetManager().HasErrorDiagnostics());
			Result<AssetMetadata> shared = ParseAssetMetadata(AsStringView(fixture.ReadProjectFile("Assets/Shared.bin.meta")));
			REQUIRE(shared.has_value());
			CHECK(shared->Owner == owner);

			// The failure is remembered: neither a refresh without changes nor another load imports it again.
			REQUIRE(fixture.GetManager().Refresh().has_value());
			CHECK_FALSE(fixture.GetManager().Load(copy).has_value());
			CHECK(counts.Get("project://Assets/Copy.pack") == 1);
			CHECK(fixture.GetManager().GetState(copy) == AssetState::Failed);
		}

		TEST_CASE("EditorAssetManager: a refresh reports each external change to the listener once")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(1));
			fixture.OpenProject(true);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			std::vector<AssetExternalChange> heard;
			fixture.GetManager().SetExternalChangeListener([&heard](const AssetExternalChange& change)
			{
				heard.push_back(change);
			});

			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(22));
			Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
			REQUIRE(refreshed.has_value());
			CHECK(refreshed->Changed == std::vector<AssetHandle>{ leaf });
			REQUIRE(heard.size() == 1);
			CHECK(heard.front().Path == fixture.ProjectPath("Assets/A.leaf"));
			CHECK(heard.front().Handle == leaf);
			CHECK(heard.front().Type == AssetType::Prefab);
			CHECK(heard.front().Kind == FileChangeKind::Modified);
			CHECK(fixture.GetManager().GetVersion(leaf) == 2);
			CHECK(counts.Get("project://Assets/A.leaf") == 2);

			// The hot reloader never reports it again: one change, one reimport, one notice, one event.
			for (double seconds = 0.0; seconds <= 2.0; seconds += 0.5)
				RunFrame(fixture, seconds);
			fixture.GetManager().WaitIdle();
			CHECK(heard.size() == 1);
			CHECK(counts.Get("project://Assets/A.leaf") == 2);
			CHECK(fixture.GetManager().GetVersion(leaf) == 2);
			const EventReadResult reloaded = fixture.GetEventLog().Read(0, std::array<EngineEventType, 1>{ EngineEventType::AssetReloaded });
			REQUIRE(reloaded.Events.size() == 1);
			CHECK(reloaded.Events.front().Id == leaf);
			CHECK(reloaded.Events.front().Path == "Assets/A.leaf");
		}

		TEST_CASE("EditorAssetManager: a poll reimports a changed source on a job and swaps it at a later frame")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(1));
			fixture.OpenProject(true);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			RunFrame(fixture, 0.0);

			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(5));
			for (double seconds = 0.5; seconds <= 2.0; seconds += 0.5)
				RunFrame(fixture, seconds);
			fixture.GetManager().WaitIdle();
			CHECK(fixture.GetManager().GetVersion(leaf) == 2);
			CHECK(ReadLeafValue(fixture.GetManager().Load(leaf).value_or(nullptr)) == 5);
			CHECK(counts.Get("project://Assets/A.leaf") == 2);
		}

		TEST_CASE("EditorAssetManager: deferred reloads are held by Refresh and published when the deferral ends")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(1));
			fixture.OpenProject(false);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			size_t heard = 0;
			fixture.GetManager().SetExternalChangeListener([&heard](const AssetExternalChange& /*change*/)
			{
				++heard;
			});

			fixture.GetManager().SetReloadsDeferred(true);
			CHECK(fixture.GetManager().AreReloadsDeferred());
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(2));
			fixture.WriteProjectText("Assets/New.leaf", MakeLeafText(9));
			Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
			REQUIRE(refreshed.has_value());
			// The new source's meta is written, but nothing is reimported or announced.
			CHECK(refreshed->CreatedMetas == std::vector<VfsPath>{ fixture.ProjectPath("Assets/New.leaf.meta") });
			CHECK(refreshed->Changed.empty());
			CHECK(refreshed->Deferred == std::vector<AssetHandle>{ leaf });
			CHECK(fixture.GetManager().GetVersion(leaf) == 1);
			CHECK(heard == 0);

			fixture.GetManager().SetReloadsDeferred(false);
			fixture.GetManager().WaitIdle();
			CHECK(heard == 2);
			CHECK(fixture.GetManager().GetVersion(leaf) == 2);
			CHECK(ReadLeafValue(fixture.GetManager().Load(leaf).value_or(nullptr)) == 2);
		}

		TEST_CASE("EditorAssetManager: a poll's report of a change Refresh already published is dropped")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(1));
			fixture.OpenProject(true);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			size_t heard = 0;
			fixture.GetManager().SetExternalChangeListener([&heard](const AssetExternalChange& /*change*/)
			{
				++heard;
			});
			RunFrame(fixture, 0.0);

			// The poll at 1.0 s reports the change (seen at 0.5 s, older than the debounce), but its main-thread continuation
			// has not run yet when Refresh detects the same change: Refresh marks it known on the watcher too late for it.
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(22));
			RunFrame(fixture, 0.5);
			fixture.GetManager().Update(1.0);
			REQUIRE(fixture.GetMainThreadQueue().GetPendingCount() == 1);
			Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
			REQUIRE(refreshed.has_value());
			CHECK(refreshed->Changed == std::vector<AssetHandle>{ leaf });
			CHECK(heard == 1);

			// The late report changes nothing: one change, one notice, one reimport.
			static_cast<void>(fixture.GetMainThreadQueue().Drain());
			fixture.GetManager().WaitIdle();
			CHECK(heard == 1);
			CHECK(counts.Get("project://Assets/A.leaf") == 2);
			CHECK(fixture.GetManager().GetVersion(leaf) == 2);
		}

		TEST_CASE("EditorAssetManager: a change the deferred hot reloader and a deferred Refresh both hold is published once")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(1));
			fixture.OpenProject(true);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			size_t heard = 0;
			fixture.GetManager().SetExternalChangeListener([&heard](const AssetExternalChange& /*change*/)
			{
				++heard;
			});
			RunFrame(fixture, 0.0);

			fixture.GetManager().SetReloadsDeferred(true);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(22));
			RunFrame(fixture, 0.5);
			RunFrame(fixture, 1.0);
			REQUIRE(fixture.GetManager().GetHotReloader() != nullptr);
			REQUIRE(fixture.GetManager().GetHotReloader()->GetDeferredChanges().size() == 1);
			Result<AssetRefreshReport> refreshed = fixture.GetManager().Refresh();
			REQUIRE(refreshed.has_value());
			CHECK(refreshed->Deferred == std::vector<AssetHandle>{ leaf });
			CHECK(heard == 0);

			fixture.GetManager().SetReloadsDeferred(false);
			fixture.GetManager().WaitIdle();
			CHECK(heard == 1);
			CHECK(counts.Get("project://Assets/A.leaf") == 2);
			CHECK(fixture.GetManager().GetVersion(leaf) == 2);
			CHECK(ReadLeafValue(fixture.GetManager().Load(leaf).value_or(nullptr)) == 22);
		}

		TEST_CASE("EditorAssetManager: an asynchronous load is Loading until its publication runs")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(4));
			fixture.OpenProject(false);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());

			JobHandle<AssetRef<Asset>> job = fixture.GetManager().LoadAsync(leaf);
			// The inline job has run; its publication waits for the next frame.
			CHECK(fixture.GetManager().GetState(leaf) == AssetState::Loading);
			Result<AssetRef<Asset>> loaded = job.Take();
			REQUIRE(loaded.has_value());
			CHECK(ReadLeafValue(*loaded) == 4);
			static_cast<void>(fixture.GetMainThreadQueue().Drain());
			CHECK(fixture.GetManager().GetState(leaf) == AssetState::Loaded);
			CHECK(fixture.GetManager().GetVersion(leaf) == 1);
			// Loading a loaded asset completes at once.
			CHECK(fixture.GetManager().LoadAsync(leaf).Take().has_value());
			CHECK(counts.Get("project://Assets/A.leaf") == 1);
		}

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3D, the activation tick's wait): WaitFor drains the
		// main-thread queue while a named import is in flight, and asks nothing of it once the named loads are published.
		TEST_CASE("EditorAssetManager: WaitFor drains the main-thread queue while a named load is Loading")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(4));
			fixture.WriteProjectText("Assets/B.leaf", MakeLeafText(5));
			fixture.OpenProject(false);
			const AssetHandle first = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());
			const AssetHandle second = fixture.GetManager().Resolve("Assets/B.leaf").value_or(AssetHandle());

			JobHandle<AssetRef<Asset>> a = fixture.GetManager().LoadAsync(first);
			REQUIRE(fixture.GetManager().GetState(first) == AssetState::Loading);
			fixture.GetManager().WaitFor(std::array{ first });
			CHECK(fixture.GetManager().GetState(first) == AssetState::Loaded);
			CHECK(fixture.GetManager().GetVersion(first) == 1);
			JobHandle<AssetRef<Asset>> b = fixture.GetManager().LoadAsync(second);
			fixture.GetManager().WaitFor(std::array{ first });
			CHECK(fixture.GetManager().GetState(second) == AssetState::Loading);
			fixture.GetManager().WaitFor(std::array{ first, second });
			CHECK(fixture.GetManager().GetState(second) == AssetState::Loaded);
			CHECK(a.Take().has_value());
			CHECK(b.Take().has_value());
		}

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3G; the editor's half, RuntimeAssetManagerTests.cpp holds
		// the Runtime's): a released asset is Unloaded with its version kept, its next load (Load, then LoadAsync) restores
		// equal cooked bytes at that version without a new one, and cooked bytes that changed meanwhile publish a new version.
		// A dependency file, a built-in, an unknown handle, a running load, a loaded asset whose source is importing again, a
		// dry run and an asset whose source's last import failed are refused.
		TEST_CASE("AssetManager: a released asset is Unloaded, and its next load gives the same data at the same version")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(4));
			fixture.WriteProjectText("Assets/B.leaf", MakeLeafText(5));
			fixture.WriteProjectText("Assets/Data.bin", "data");
			const AssetHandle dependency(0x3000000000000002ull);
			fixture.WriteProjectText("Assets/Data.bin.meta", SerializeAssetMetadata(MakeDependencyMetadata(dependency, AssetHandle(0x3000000000000001ull))));
			fixture.OpenProject(false);
			EditorAssetManager& manager = fixture.GetManager();
			const AssetHandle leaf = manager.Resolve("Assets/A.leaf").value_or(AssetHandle());
			const AssetHandle other = manager.Resolve("Assets/B.leaf").value_or(AssetHandle());
			const Result<AssetRef<Asset>> first = manager.Load(leaf);
			REQUIRE(first.has_value());
			REQUIRE(manager.GetVersion(leaf) == 1);

			const uint64_t revision = manager.GetVersionRevision();
			REQUIRE(manager.Release(leaf).has_value());
			CHECK(manager.GetState(leaf) == AssetState::Unloaded);
			CHECK(manager.GetVersion(leaf) == 1);
			CHECK(manager.GetVersionRevision() > revision);
			CHECK(manager.FindPublished(leaf) == nullptr);
			CHECK(ReadLeafValue(*first) == 4);        // a reference handed out before stays valid
			CHECK(manager.Release(leaf).has_value()); // Unloaded: nothing to do

			const Result<AssetRef<Asset>> again = manager.Load(leaf);
			REQUIRE(again.has_value());
			CHECK(manager.GetState(leaf) == AssetState::Loaded);
			CHECK(manager.GetVersion(leaf) == 1);
			CHECK(ReadLeafValue(*again) == 4);

			REQUIRE(manager.Release(leaf).has_value());
			JobHandle<AssetRef<Asset>> async = manager.LoadAsync(leaf);
			REQUIRE(manager.GetState(leaf) == AssetState::Loading);
			const Status running = manager.Release(leaf);
			REQUIRE_FALSE(running.has_value());
			CHECK(running.error().GetCode() == ErrorCode::InvalidState);
			manager.WaitFor(std::array{ leaf });
			const Result<AssetRef<Asset>> published = async.Take();
			REQUIRE(published.has_value());
			CHECK(ReadLeafValue(*published) == 4);
			CHECK(manager.GetVersion(leaf) == 1);

			// Changed bytes after a release are a new version, as a hot reload's.
			REQUIRE(manager.Release(leaf).has_value());
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(9));
			REQUIRE(manager.Refresh().has_value());
			manager.WaitIdle();
			const Result<AssetRef<Asset>> changed = manager.Load(leaf);
			REQUIRE(changed.has_value());
			CHECK(ReadLeafValue(*changed) == 9);
			CHECK(manager.GetVersion(leaf) == 2);

			const auto refused = [&manager](AssetHandle handle)
			{
				const Status status = manager.Release(handle);
				return status.has_value() ? ErrorCode::Unknown : status.error().GetCode();
			};
			CHECK(refused(AssetHandle()) == ErrorCode::InvalidArgument);
			CHECK(refused(BuiltinAssetHandles::CubeMesh) == ErrorCode::InvalidArgument);
			CHECK(refused(dependency) == ErrorCode::InvalidArgument);
			CHECK(refused(AssetHandle(0x0123456789abcdefULL)) == ErrorCode::NotFound);
			REQUIRE(manager.Load(other).has_value());
			manager.BeginDryRun();
			CHECK(refused(other) == ErrorCode::InvalidState);
			manager.EndDryRun();
			CHECK(manager.GetState(other) == AssetState::Loaded);

			// The W65.3 review's finding 2b: a loaded asset whose source imports again (a reimport in flight, as a hot reload's
			// or a sibling artifact's load starts one) is refused for now, InvalidState, and released once the import published.
			JobHandle<AssetImportOutcome> reimport = manager.ReimportAsync(other);
			CHECK(manager.GetState(other) == AssetState::Loaded);
			CHECK(refused(other) == ErrorCode::InvalidState);
			manager.WaitIdle();
			CHECK(reimport.Take().has_value());
			CHECK(manager.Release(other).has_value());

			// Finding 3e: after its source's last import failed, the published artifact is the last good one, which nothing
			// could load again: kept, InvalidState.
			REQUIRE(manager.Load(other).has_value());
			{
				Test::ExpectLog failure(LogLevel::Error, "Assets/B.leaf");
				fixture.WriteProjectText("Assets/B.leaf", "not a leaf");
				REQUIRE(manager.Refresh().has_value());
				manager.WaitIdle();
				static_cast<void>(manager.Load(other));
			}
			CHECK(manager.GetState(other) == AssetState::Loaded);
			CHECK(refused(other) == ErrorCode::InvalidState);
		}

		// ADR 0022 decision 5: a LoadAsync publication is observed when the main thread publishes it; scans and other
		// imports that no LoadAsync requested are not loads and are never observed.
		TEST_CASE("EditorAssetManager: the load observer sees a LoadAsync publication when the main thread publishes it")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(4));
			fixture.WriteProjectText("Assets/B.leaf", MakeLeafText(5));
			fixture.OpenProject(false);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());
			std::vector<AssetHandle> seen;
			fixture.GetManager().SetLoadObserver([&seen](AssetHandle loaded)
			{
				seen.push_back(loaded);
			});

			JobHandle<AssetRef<Asset>> job = fixture.GetManager().LoadAsync(leaf);
			CHECK(seen.empty());
			static_cast<void>(fixture.GetMainThreadQueue().Drain());
			CHECK(seen == std::vector<AssetHandle>{ leaf });
			CHECK(job.Take().has_value());
			// A loaded asset completes through Load, which observes it again.
			CHECK(fixture.GetManager().LoadAsync(leaf).Take().has_value());
			CHECK(seen == std::vector<AssetHandle>{ leaf, leaf });
			// A refresh imports nothing that was not requested by a load, so nothing new is observed.
			REQUIRE(fixture.GetManager().Refresh().has_value());
			fixture.GetManager().WaitIdle();
			fixture.GetManager().SetLoadObserver({});
			CHECK(seen == std::vector<AssetHandle>{ leaf, leaf });
		}

		TEST_CASE("EditorAssetManager: an older asynchronous reimport's completion is dropped")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(1));
			fixture.OpenProject(false);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(leaf).has_value());

			// Two overlapping reimports of one handle (inline jobs: both have imported before either is published).
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(2));
			JobHandle<AssetImportOutcome> older = fixture.GetManager().ReimportAsync(leaf);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(3));
			JobHandle<AssetImportOutcome> newer = fixture.GetManager().ReimportAsync(leaf);
			CHECK(older.Take().has_value());
			CHECK(newer.Take().has_value());
			fixture.GetManager().WaitIdle();
			// Only the newest completion is published: one new version, with the newest content.
			CHECK(ReadLeafValue(fixture.GetManager().Load(leaf).value_or(nullptr)) == 3);
			CHECK(fixture.GetManager().GetVersion(leaf) == 2);
		}

		TEST_CASE("EditorAssetManager: the write observer hears the manager's own metas with their hashes")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			// Each event with the hash of the file as it is when the observer hears of it (after the manager processed it).
			std::vector<std::pair<AssetWriteEvent, uint64_t>> events;
			fixture.GetManager().SetWriteObserver([&events, &fixture](const AssetWriteEvent& event)
			{
				events.emplace_back(event, XXH64(fixture.ReadProjectFile(event.Path.GetPath())));
			});
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Data.bin"]})");
			fixture.WriteProjectText("Assets/Data.bin", "data");
			fixture.OpenProject(false);
			const AssetHandle pack = fixture.GetManager().Resolve("Assets/Kit.pack").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(pack).has_value());

			// The batch's two metas, then the pack's .meta rewritten with its sub-asset.
			REQUIRE(events.size() == 3);
			for (const auto& [event, fileHash] : events)
			{
				CAPTURE(event.Path.ToString());
				CHECK(event.Kind == AssetWriteKind::Written);
				CHECK(event.ContentHash == fileHash);
			}
			CHECK(events[0].first.Path == fixture.ProjectPath("Assets/Data.bin.meta"));
			CHECK(events[1].first.Path == fixture.ProjectPath("Assets/Kit.pack.meta"));
			CHECK(events[2].first.Path == fixture.ProjectPath("Assets/Kit.pack.meta"));
			CHECK(events[2].second == XXH64(fixture.ReadProjectFile("Assets/Kit.pack.meta")));
		}

		TEST_CASE("EditorAssetManager: the writes an import's publication makes carry the write context taken when the import started")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			std::vector<AssetWriteEvent> events;
			fixture.GetManager().SetWriteObserver([&events](const AssetWriteEvent& event)
			{
				events.push_back(event);
			});
			const auto makeContext = [](uint64_t id)
			{
				return CreateRef<const AssetWriteContext>(AssetWriteContext{ .Id = id });
			};
			const auto checkContexts = [&events](uint64_t id)
			{
				for (const AssetWriteEvent& event : events)
				{
					CAPTURE(event.Path.ToString());
					CHECK(event.WriteContextId == id);
				}
			};
			// Context 7 is current, as EditorContext::SetWriteAttribution makes a request's token current.
			Ref<const AssetWriteContext> seven = makeContext(7);
			const std::weak_ptr<const AssetWriteContext> sevenHeld = seven;
			fixture.GetManager().SetWriteContext(seven);
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Data.bin"]})");
			fixture.WriteProjectText("Assets/Data.bin", "data");
			fixture.WriteProjectText("Assets/Ref.leaf", MakeLeafText(1));
			fixture.OpenProject(false);
			// The open's batch writes Data.bin.meta, Kit.pack.meta and Ref.leaf.meta itself: no import's publication.
			REQUIRE(events.size() == 3);
			checkContexts(0);
			const AssetHandle pack = fixture.GetManager().Resolve("Assets/Kit.pack").value_or(AssetHandle());
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/Ref.leaf").value_or(AssetHandle());
			REQUIRE(pack.IsValid());
			REQUIRE(leaf.IsValid());
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			events.clear();

			// The pack now reads a second file that has no .meta and references the standalone leaf by handle. Its reimport
			// starts under context 7; context 9 is current before the publication (inline jobs: the import has run, its
			// publication waits for the main-thread queue), and the import holds context 7 until then.
			fixture.WriteProjectText("Assets/More.bin", "more");
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Data.bin", "More.bin", "Ref.leaf"]})");
			JobHandle<AssetImportOutcome> reimport = fixture.GetManager().ReimportAsync(pack);
			fixture.GetManager().SetWriteContext(makeContext(9));
			seven.reset();
			CHECK_FALSE(sevenHeld.expired());
			REQUIRE(events.empty());
			static_cast<void>(fixture.GetMainThreadQueue().Drain());
			const Result<AssetImportOutcome> outcome = reimport.Take();
			REQUIRE_MESSAGE(outcome.has_value(), outcome.error().ToString());
			// The publication's two writes, the dependency meta of More.bin and the pack's .meta rewritten with its sub-assets
			// (it was never imported, so its .meta had none), carry the context the import started with, which nothing holds
			// once the import is published (EditorContext's Id -> attribution entry is pruned then).
			REQUIRE(events.size() == 2);
			CHECK(events[0].Path == fixture.ProjectPath("Assets/More.bin.meta"));
			CHECK(events[1].Path == fixture.ProjectPath("Assets/Kit.pack.meta"));
			checkContexts(7);
			CHECK(sevenHeld.expired());

			// A ticket begun while a publication runs keeps that publication's context: the leaf's reimport starts under
			// context 11 and is published at a Drain while context 12 is current; its changed artifact reimports the pack that
			// references it, which now also reads Extra.bin, and the pack's publication at the next Drain writes under 11.
			events.clear();
			Ref<const AssetWriteContext> eleven = makeContext(11);
			const std::weak_ptr<const AssetWriteContext> elevenHeld = eleven;
			fixture.GetManager().SetWriteContext(std::move(eleven));
			fixture.WriteProjectText("Assets/Ref.leaf", MakeLeafText(2));
			fixture.WriteProjectText("Assets/Extra.bin", "extra");
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Data.bin", "More.bin", "Ref.leaf", "Extra.bin"]})");
			JobHandle<AssetImportOutcome> leafReimport = fixture.GetManager().ReimportAsync(leaf);
			fixture.GetManager().SetWriteContext(makeContext(12));
			static_cast<void>(fixture.GetMainThreadQueue().Drain());
			static_cast<void>(fixture.GetMainThreadQueue().Drain());
			const Result<AssetImportOutcome> leafOutcome = leafReimport.Take();
			REQUIRE_MESSAGE(leafOutcome.has_value(), leafOutcome.error().ToString());
			REQUIRE(events.size() == 2);
			CHECK(events[0].Path == fixture.ProjectPath("Assets/Extra.bin.meta"));
			CHECK(events[1].Path == fixture.ProjectPath("Assets/Kit.pack.meta"));
			checkContexts(11);
			CHECK(elevenHeld.expired());

			// A superseded import's context is released with its dropped completion: two overlapping reimports (inline jobs:
			// both have imported before either is published) under contexts 13 and 14; only the newer one publishes.
			events.clear();
			Ref<const AssetWriteContext> thirteen = makeContext(13);
			const std::weak_ptr<const AssetWriteContext> thirteenHeld = thirteen;
			fixture.GetManager().SetWriteContext(std::move(thirteen));
			JobHandle<AssetImportOutcome> older = fixture.GetManager().ReimportAsync(pack);
			fixture.GetManager().SetWriteContext(makeContext(14));
			fixture.WriteProjectText("Assets/Last.bin", "last");
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Data.bin", "More.bin", "Ref.leaf", "Extra.bin", "Last.bin"]})");
			JobHandle<AssetImportOutcome> newer = fixture.GetManager().ReimportAsync(pack);
			fixture.GetManager().SetWriteContext(nullptr);
			CHECK(older.Take().has_value());
			CHECK(newer.Take().has_value());
			fixture.GetManager().WaitIdle();
			CHECK(thirteenHeld.expired());
			REQUIRE(events.size() == 2);
			CHECK(events[0].Path == fixture.ProjectPath("Assets/Last.bin.meta"));
			CHECK(events[1].Path == fixture.ProjectPath("Assets/Kit.pack.meta"));
			checkContexts(14);

			// A write through the writer is no import's publication, whatever context is current.
			events.clear();
			fixture.GetManager().SetWriteContext(makeContext(15));
			const std::string notes = MakeLeafText(1);
			REQUIRE(fixture.GetManager().GetWriter().Write(fixture.ProjectPath("Assets/Notes.leaf"), AsBytes(notes)).has_value());
			REQUIRE_FALSE(events.empty());
			CHECK(events.front().WriteContextId == 0);
		}

		TEST_CASE("EditorAssetManager: a read-only project registers transient metas and writes nothing")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Data.bin"]})");
			fixture.WriteProjectText("Assets/Data.bin", "data");
			Result<AssetRefreshReport> opened = fixture.GetManager().OpenProject({
				.AssetsRoot = fixture.ProjectPath("Assets"),
				.CacheRoot = Test::ParseVfsPath("cache://"),
				.ReadOnly = true,
				.HotReload = true,
			});
			REQUIRE_MESSAGE(opened.has_value(), opened.error().ToString());
			CHECK(fixture.GetManager().GetHotReloader() == nullptr);
			const AssetHandle expected(Hash64(0, std::string_view("Assets/Kit.pack")));
			CHECK(fixture.GetManager().Resolve("Assets/Kit.pack") == expected);
			CHECK_FALSE(fixture.GetVfs().Exists(fixture.ProjectPath("Assets/Kit.pack.meta")));
			CHECK_FALSE(fixture.GetVfs().Exists(fixture.ProjectPath("Assets/Data.bin.meta")));
			const AssetRecord* data = fixture.GetManager().GetRegistry().FindBySourcePath(fixture.ProjectPath("Assets/Data.bin"));
			REQUIRE(data != nullptr);
			CHECK(data->Metadata.Kind == AssetMetaKind::Dependency);
			CHECK(data->Metadata.Handle == AssetHandle(Hash64(0, std::string_view("Assets/Data.bin"))));
			CHECK(data->Metadata.Owner == expected);
			REQUIRE(fixture.GetManager().Load(expected).has_value());
			CHECK(fixture.GetManager().GetMetadata(expected)->SubAssets.size() == 1);
			CHECK_FALSE(fixture.GetVfs().Exists(fixture.ProjectPath("Assets/Kit.pack.meta")));

			// The transient metas survive a rescan with the same handles.
			REQUIRE(fixture.GetManager().Refresh().has_value());
			CHECK(fixture.GetManager().Resolve("Assets/Kit.pack") == expected);
			CHECK(fixture.GetManager().GetRegistry().GetDependencyRecords(expected).size() == 1);
		}

		TEST_CASE("EditorAssetManager: the last session's locations keep a duplicated handle with its original")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/Levels/Track.leaf", MakeLeafText(1));
			fixture.OpenProject(false);
			const AssetHandle track = fixture.GetManager().Resolve("Assets/Levels/Track.leaf").value_or(AssetHandle());
			REQUIRE(track.IsValid());
			Result<std::string> locations = fixture.GetVfs().ReadText(Test::ParseVfsPath("cache://AssetLocations.json"));
			REQUIRE(locations.has_value());
			CHECK(locations->find(track.ToString()) != std::string::npos);
			CHECK(locations->find("\"Assets/Levels/Track.leaf\"") != std::string::npos);
			fixture.GetManager().CloseProject();

			// While the editor is closed, a file manager copies the pair to a shorter path, which would win by length alone.
			fixture.WriteProjectText("Assets/Track.leaf", MakeLeafText(1));
			fixture.WriteProjectFile("Assets/Track.leaf.meta", fixture.ReadProjectFile("Assets/Levels/Track.leaf.meta"));
			const AssetRefreshReport reopened = fixture.OpenProject(false);
			REQUIRE(reopened.Diagnostics.size() == 1);
			CHECK(reopened.Diagnostics.front().Code == AssetDuplicateHandleCode);
			CHECK(reopened.Diagnostics.front().Path == "Assets/Track.leaf.meta");
			CHECK(fixture.GetManager().Resolve("Assets/Levels/Track.leaf") == track);
			CHECK(fixture.GetManager().HasErrorDiagnostics());
		}

		TEST_CASE("EditorAssetManager: a dry run's imports leave no version, state or cache trace")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(1));
			fixture.OpenProject(false);
			const AssetHandle leaf = fixture.GetManager().Resolve("Assets/A.leaf").value_or(AssetHandle());

			fixture.GetManager().BeginDryRun();
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			CHECK(fixture.GetManager().GetVersion(leaf) == 1);
			fixture.GetManager().EndDryRun();
			CHECK(fixture.GetManager().GetVersion(leaf) == 0);
			CHECK(fixture.GetManager().GetState(leaf) == AssetState::Unloaded);
			// The dry run stored nothing in the cache: the next load imports again.
			REQUIRE(fixture.GetManager().Load(leaf).has_value());
			CHECK(counts.Get("project://Assets/A.leaf") == 2);
		}

		TEST_CASE("EditorAssetManager: imports on worker threads are published on the main thread")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture(1, 2);
			RegisterTestImporters(fixture, counts);
			for (int index = 0; index < 8; ++index)
				fixture.WriteProjectText(std::format("Assets/Leaf{}.leaf", index), MakeLeafText(index));
			fixture.OpenProject(false);

			std::vector<std::pair<AssetHandle, JobHandle<AssetRef<Asset>>>> jobs;
			for (int index = 0; index < 8; ++index)
			{
				const AssetHandle leaf = fixture.GetManager().Resolve(std::format("Assets/Leaf{}.leaf", index)).value_or(AssetHandle());
				REQUIRE(leaf.IsValid());
				jobs.emplace_back(leaf, fixture.GetManager().LoadAsync(leaf));
			}
			fixture.GetManager().WaitIdle();
			for (size_t index = 0; index < jobs.size(); ++index)
			{
				CAPTURE(index);
				Result<AssetRef<Asset>> loaded = jobs[index].second.Take();
				REQUIRE(loaded.has_value());
				CHECK(ReadLeafValue(*loaded) == static_cast<int64_t>(index));
				CHECK(fixture.GetManager().GetState(jobs[index].first) == AssetState::Loaded);
				CHECK(fixture.GetManager().GetVersion(jobs[index].first) == 1);
			}
		}

		TEST_CASE("EditorAssetManager: the second load of a source comes from the cache")
		{
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Data.bin"]})");
			fixture.WriteProjectText("Assets/Data.bin", "data");
			fixture.OpenProject(false);
			const AssetHandle pack = fixture.GetManager().Resolve("Assets/Kit.pack").value_or(AssetHandle());
			REQUIRE(fixture.GetManager().Load(pack).has_value());
			fixture.GetManager().CloseProject();

			fixture.OpenProject(false);
			REQUIRE(fixture.GetManager().Load(pack).has_value());
			CHECK(counts.Get("project://Assets/Kit.pack") == 1);
			// A changed dependency file makes the entry stale even though the source's key is the same.
			fixture.GetManager().CloseProject();
			fixture.WriteProjectText("Assets/Data.bin", "other");
			fixture.OpenProject(false);
			REQUIRE(fixture.GetManager().Load(pack).has_value());
			CHECK(counts.Get("project://Assets/Kit.pack") == 2);
		}

		// M8 (§7.4, §7.5; Docs/Decisions/0013-m8-decisions.md decision 9): an editor without a GPU serves an environment from
		// any cooked bake with the same cache key.

		TEST_CASE("EditorAssetManager: without a GPU an environment is served from a cooked bake with the same key")
		{
			Test::AssetTestFixture fixture;
			const Buffer orange = MakeFlatHdr(16, glm::vec3(2.0f, 0.5f, 0.125f));
			fixture.WriteProjectFile("Assets/Environments/Orange.hdr", orange);
			fixture.OpenProject(false);
			const AssetHandle handle = fixture.GetManager().Resolve("Assets/Environments/Orange.hdr").value_or(AssetHandle());
			REQUIRE(handle.IsValid());
			CHECK(fixture.GetManager().GetAssetType(handle) == AssetType::Environment);

			// A GPU editor baked the same bytes for another source (a copy of the file elsewhere in the project).
			const uint64_t key = ComputeEnvironmentKey(fixture, orange);
			const EnvironmentData baked = MakeBakedEnvironment(0x3C00);
			StoreEnvironmentBake(fixture, "cache://", AssetHandle(0x0123456789abcdefull), key, baked);
			Result<AssetRef<Asset>> loaded = fixture.GetManager().Load(handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<EnvironmentData> environment = AssetCast<EnvironmentData>(*loaded);
			REQUIRE(environment != nullptr);
			CHECK(environment->IrradianceSH9 == baked.IrradianceSH9);
			CHECK(environment->Specular.Texels == baked.Specular.Texels);

			// It is stored under the source's own handle too, where the exporter and the next session look for it.
			const AssetCache cache(fixture.GetVfs(), Test::ParseVfsPath("cache://"));
			const Result<std::optional<CachedImport>> own = cache.Find(handle, key);
			REQUIRE(own.has_value());
			REQUIRE(own->has_value());
			CHECK((*own)->Import.Artifacts.front().Handle == handle);
			const Result<std::vector<AssetHandle>> sources = cache.FindSourcesWithKey(key);
			REQUIRE(sources.has_value());
			CHECK(*sources == std::vector<AssetHandle>{ AssetHandle(0x0123456789abcdefull), handle });

			// A reimport bypasses the cache, but a bake cannot be redone here: it is served from the source's own entry.
			const Result<AssetImportOutcome> reimported = fixture.GetManager().Reimport(handle);
			REQUIRE_MESSAGE(reimported.has_value(), reimported.error().ToString());
			CHECK(reimported->FromCache);
			CHECK(CountDiagnostics(fixture.GetManager(), AssetImportFailedCode, handle) == 0);
		}

		TEST_CASE("EditorAssetManager: an environment bake that fails while the device is lost is not remembered, and imports after the recovery")
		{
			// M18's milestone review (Docs/Decisions/0029-m18-contract.md decision 28: on a lost device a Gpu error is the loss):
			// the import fails with the bake's Gpu error, without an ASSET_IMPORT_FAILED diagnostic or event and without a
			// remembered failure, so every Load imports again, and the first one after the recovery bakes and loads. Before the
			// fix the failure was remembered and the environment stayed failed for the session.
			LosableBaker baker;
			Test::AssetTestFixture fixture(Test::AssetTestFixtureOptions{ .EnvironmentBaker = &baker });
			fixture.WriteProjectFile("Assets/Environments/Orange.hdr", MakeFlatHdr(16, glm::vec3(2.0f, 0.5f, 0.125f)));
			fixture.OpenProject(false);
			const AssetHandle handle = fixture.GetManager().Resolve("Assets/Environments/Orange.hdr").value_or(AssetHandle());
			REQUIRE(handle.IsValid());

			baker.Lost = true;
			for (int attempt = 0; attempt < 2; ++attempt)
			{
				CAPTURE(attempt);
				const Result<AssetRef<Asset>> lost = fixture.GetManager().Load(handle);
				REQUIRE_FALSE(lost.has_value());
				CHECK(lost.error().GetCode() == ErrorCode::Gpu);
			}
			CHECK(baker.Bakes == 2);
			CHECK(fixture.GetManager().GetState(handle) != AssetState::Failed);
			CHECK(CountDiagnostics(fixture.GetManager(), AssetImportFailedCode, handle) == 0);
			const std::array failedEvents = { EngineEventType::AssetImportFailed };
			CHECK(fixture.GetEventLog().Read(0, failedEvents).Events.empty());

			// The frame boundary recovered the device.
			baker.Lost = false;
			const Result<AssetRef<Asset>> loaded = fixture.GetManager().Load(handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK(baker.Bakes == 3);
			CHECK(fixture.GetManager().GetState(handle) == AssetState::Loaded);
			CHECK(AssetCast<EnvironmentData>(*loaded) != nullptr);
			CHECK(CountDiagnostics(fixture.GetManager(), AssetImportFailedCode, handle) == 0);
		}

		TEST_CASE("EditorAssetManager: without a GPU a copy of a built-in HDRI is served from the engine cooked cache")
		{
			Test::AssetTestFixture fixture(Test::AssetTestFixtureOptions{ .EngineResources = true });
			const Result<Buffer> studio = FileSystem::ReadFile(Test::GetRepositoryRoot() / "Resources/Environments/Studio.hdr");
			REQUIRE_MESSAGE(studio.has_value(), studio.error().ToString());
			fixture.WriteProjectFile("Assets/Environments/StudioCopy.hdr", *studio);
			fixture.OpenProject(false);
			const AssetHandle handle = fixture.GetManager().Resolve("Assets/Environments/StudioCopy.hdr").value_or(AssetHandle());
			REQUIRE(handle.IsValid());

			// The engine cooked cache holds the Studio built-in's bake (default settings, so the same key).
			const EnvironmentData baked = MakeBakedEnvironment(0x3800);
			StoreEnvironmentBake(fixture, "enginecache://", BuiltinAssetHandles::StudioEnvironment, ComputeEnvironmentKey(fixture, *studio), baked);
			Result<AssetRef<Asset>> loaded = fixture.GetManager().Load(handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<EnvironmentData> environment = AssetCast<EnvironmentData>(*loaded);
			REQUIRE(environment != nullptr);
			CHECK(environment->Skybox.Texels == baked.Skybox.Texels);
		}

		// World Tree brief 14 (§7.4): an editor without a graphics device defers the bake of an environment no cache holds to
		// the next editor with a GPU. The import succeeds with a warning naming the deferred bake and the GPU hint, and it is
		// not an asset error. Before the fix the import failed with ASSET_IMPORT_FAILED, an asset error that blocked play of
		// every scene.
		TEST_CASE("EditorAssetManager: without a GPU an environment no cache holds defers its bake with a warning, not an asset error")
		{
			Test::AssetTestFixture fixture;
			EditorAssetManager& manager = fixture.GetManager();
			const Buffer blue = MakeFlatHdr(16, glm::vec3(0.125f, 0.25f, 1.0f));
			fixture.WriteProjectFile("Assets/Environments/Blue.hdr", blue);
			fixture.OpenProject(false);
			const AssetHandle handle = manager.Resolve("Assets/Environments/Blue.hdr").value_or(AssetHandle());
			REQUIRE(handle.IsValid());
			// A bake of other bytes has another key and is not used.
			StoreEnvironmentBake(fixture, "cache://", AssetHandle(0x0123456789abcdefull), ComputeEnvironmentKey(fixture, MakeFlatHdr(16, glm::vec3(1.0f))),
				MakeBakedEnvironment(0x3C00));

			// It does not load here: Load returns the importer's Unsupported with the GPU hint, and the state stays Unloaded.
			const Result<AssetRef<Asset>> loaded = manager.Load(handle);
			REQUIRE_FALSE(loaded.has_value());
			CHECK(loaded.error().GetCode() == ErrorCode::Unsupported);
			CHECK(loaded.error().GetHint() == EnvironmentImporter::GpuHint);
			CHECK(manager.GetState(handle) == AssetState::Unloaded);
			// A replay's fingerprint leaves an asset whose cooked hash is Unsupported out (ReplayFingerprint.cpp).
			const Result<uint64_t> hash = manager.GetCookedHash(handle);
			REQUIRE_FALSE(hash.has_value());
			CHECK(hash.error().GetCode() == ErrorCode::Unsupported);

			// An import (asset.import, asset.reimport) succeeds, its one diagnostic the deferral's warning.
			const Result<AssetImportOutcome> imported = manager.Reimport(handle);
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			CHECK(imported->Handle == handle);
			CHECK(imported->SubAssets.empty());
			REQUIRE(imported->Diagnostics.size() == 1);
			const AssetDiagnostic& warning = imported->Diagnostics.front();
			CHECK(warning.Severity == DiagnosticSeverity::Warning);
			CHECK(warning.Code == AssetBakeDeferredCode);
			CHECK(warning.Asset == handle);
			CHECK(warning.Path == "Assets/Environments/Blue.hdr");
			CHECK(warning.Message.find("deferred to the next editor with a GPU") != std::string::npos);
			CHECK(warning.Hint == EnvironmentImporter::GpuHint);

			// The manager records the warning, not an asset error, and no AssetImportFailed event.
			CHECK(CountDiagnostics(manager, AssetBakeDeferredCode, handle) == 1);
			CHECK(CountDiagnostics(manager, AssetImportFailedCode, handle) == 0);
			CHECK_FALSE(manager.HasErrorDiagnostics());
			CHECK(manager.GetErrorDiagnostics().empty());
			const std::array failedEvents = { EngineEventType::AssetImportFailed };
			CHECK(fixture.GetEventLog().Read(0, failedEvents).Events.empty());
			// Nothing is cached for it: the next editor with a GPU bakes the source.
			const AssetCache cache(fixture.GetVfs(), Test::ParseVfsPath("cache://"));
			const Result<std::optional<CachedImport>> own = cache.Find(handle, ComputeEnvironmentKey(fixture, blue));
			REQUIRE(own.has_value());
			CHECK_FALSE(own->has_value());
		}

		TEST_CASE("EditorAssetManager: without a GPU an environment source that cannot be decoded is still an asset error")
		{
			// World Tree brief 14: only the bake is deferred. A source the importer cannot decode fails as before, and the
			// deferral and the failure replace each other as the source changes.
			Test::AssetTestFixture fixture;
			EditorAssetManager& manager = fixture.GetManager();
			fixture.WriteProjectText("Assets/Environments/Broken.hdr", "#?RADIANCE\nnot an image");
			fixture.OpenProject(false);
			const AssetHandle handle = manager.Resolve("Assets/Environments/Broken.hdr").value_or(AssetHandle());
			REQUIRE(handle.IsValid());
			{
				const Test::ExpectLog failure(LogLevel::Error, "Assets/Environments/Broken.hdr");
				const Result<AssetRef<Asset>> loaded = manager.Load(handle);
				REQUIRE_FALSE(loaded.has_value());
				CHECK(loaded.error().GetCode() == ErrorCode::ImportFailed);
			}
			CHECK(manager.GetState(handle) == AssetState::Failed);
			CHECK(CountDiagnostics(manager, AssetImportFailedCode, handle) == 1);
			CHECK(CountDiagnostics(manager, AssetBakeDeferredCode, handle) == 0);
			CHECK(manager.HasErrorDiagnostics());

			// Repaired, the source decodes, and its bake is deferred: the warning replaces the error.
			fixture.WriteProjectFile("Assets/Environments/Broken.hdr", MakeFlatHdr(16, glm::vec3(0.5f)));
			REQUIRE(manager.Refresh().has_value());
			CHECK(manager.GetState(handle) == AssetState::Unloaded);
			CHECK(CountDiagnostics(manager, AssetImportFailedCode, handle) == 0);
			CHECK(CountDiagnostics(manager, AssetBakeDeferredCode, handle) == 1);
			CHECK_FALSE(manager.HasErrorDiagnostics());

			// Broken again, it is an asset error again, without the warning.
			fixture.WriteProjectText("Assets/Environments/Broken.hdr", "not an image");
			{
				const Test::ExpectLog failure(LogLevel::Error, "Assets/Environments/Broken.hdr");
				REQUIRE(manager.Refresh().has_value());
			}
			CHECK(CountDiagnostics(manager, AssetImportFailedCode, handle) == 1);
			CHECK(CountDiagnostics(manager, AssetBakeDeferredCode, handle) == 0);
			CHECK(manager.HasErrorDiagnostics());
		}

		TEST_CASE("EditorAssetManager: a deferred environment bake is baked by the next editor with a GPU, whose bake every editor then loads")
		{
			// World Tree brief 14: the deferral is remembered by this session only, never cached, so the next manager with an
			// environment baker (an editor with a graphics device) imports and bakes the source, and an editor without one
			// then loads that bake from the cache.
			Test::AssetTestFixture fixture;
			fixture.WriteProjectFile("Assets/Environments/Orange.hdr", MakeFlatHdr(16, glm::vec3(2.0f, 0.5f, 0.125f)));
			fixture.OpenProject(false);
			const AssetHandle handle = fixture.GetManager().Resolve("Assets/Environments/Orange.hdr").value_or(AssetHandle());
			REQUIRE(handle.IsValid());
			REQUIRE(fixture.GetManager().Reimport(handle).has_value());
			REQUIRE(CountDiagnostics(fixture.GetManager(), AssetBakeDeferredCode, handle) == 1);
			fixture.GetManager().CloseProject();

			LosableBaker baker;
			const AssetProjectSpecification project{ .AssetsRoot = fixture.ProjectPath("Assets"), .CacheRoot = Test::ParseVfsPath("cache://"), .ReadOnly = false, .HotReload = false };
			{
				EditorAssetManager withGpu({
					.Vfs = &fixture.GetVfs(),
					.Jobs = &fixture.GetJobSystem(),
					.MainThread = &fixture.GetMainThreadQueue(),
					.Events = &fixture.GetEventLog(),
					.Registry = &fixture.GetRegistry(),
					.IdGenerator = &fixture.GetGenerator(),
					.Importers = &fixture.GetImporters(),
					.Loaders = &fixture.GetLoaders(),
					.EnvironmentBaker = &baker,
				});
				const Result<AssetRefreshReport> opened = withGpu.OpenProject(project);
				REQUIRE_MESSAGE(opened.has_value(), opened.error().ToString());
				const Result<AssetRef<Asset>> baked = withGpu.Load(handle);
				REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
				CHECK(baker.Bakes == 1);
				CHECK(withGpu.GetState(handle) == AssetState::Loaded);
				CHECK(CountDiagnostics(withGpu, AssetBakeDeferredCode, handle) == 0);
			}

			// The editor without a device opens the project again (the manager with the baker closed it as it went) and loads the
			// stored bake.
			fixture.OpenProject(false);
			const Result<AssetRef<Asset>> loaded = fixture.GetManager().Load(handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<EnvironmentData> environment = AssetCast<EnvironmentData>(*loaded);
			REQUIRE(environment != nullptr);
			CHECK(environment->IrradianceSH9 == MakeBakedEnvironment(0x3C00).IrradianceSH9);
			CHECK(CountDiagnostics(fixture.GetManager(), AssetBakeDeferredCode, handle) == 0);
		}

		// World Tree brief 14 (§12.4): editor play refuses only a scene that references an asset in error, so the manager names
		// the errors of what a scene document reaches: its components' references and what those reference, through the
		// dependency graph.
		TEST_CASE("EditorAssetManager: FindReferencedAssetErrors names the assets in error a document reaches, directly or through what they reference")
		{
			Test::AssetTestFixture fixture;
			EditorAssetManager& manager = fixture.GetManager();
			fixture.WriteProjectText("Assets/Textures/Broken.png", "not a png");
			fixture.WriteProjectFile("Assets/Textures/Good.png", Test::MakeTestPng(4, 4));
			fixture.WriteProjectFile("Assets/Environments/Sky.hdr", MakeFlatHdr(16, glm::vec3(0.5f)));
			fixture.OpenProject(false);
			const AssetHandle broken = manager.Resolve("Assets/Textures/Broken.png").value_or(AssetHandle());
			const AssetHandle good = manager.Resolve("Assets/Textures/Good.png").value_or(AssetHandle());
			const AssetHandle sky = manager.Resolve("Assets/Environments/Sky.hdr").value_or(AssetHandle());
			REQUIRE(broken.IsValid());
			REQUIRE(good.IsValid());
			REQUIRE(sky.IsValid());
			{
				const Test::ExpectLog failure(LogLevel::Error, "Assets/Textures/Broken.png");
				REQUIRE_FALSE(manager.Load(broken).has_value());
			}
			REQUIRE_FALSE(manager.Load(sky).has_value()); // a deferred bake: a warning, no error

			// Materials over each texture, and one whose own source does not import; the refresh imports them, so the graph
			// knows what each references.
			const auto material = [](AssetHandle texture)
			{
				return std::format(R"({{"Format": "Material", "Version": 2, "BaseColorMap": "{}"}})", texture.ToString());
			};
			fixture.WriteProjectText("Assets/Materials/OverBroken.material", material(broken));
			fixture.WriteProjectText("Assets/Materials/OverGood.material", material(good));
			fixture.WriteProjectText("Assets/Materials/Unrelated.material", "{ \"Format\": \"Material\", ");
			{
				const Test::ExpectLog failure(LogLevel::Error, "Assets/Materials/Unrelated.material");
				REQUIRE(manager.Refresh().has_value());
			}
			const AssetHandle overBroken = manager.Resolve("Assets/Materials/OverBroken.material").value_or(AssetHandle());
			const AssetHandle overGood = manager.Resolve("Assets/Materials/OverGood.material").value_or(AssetHandle());
			const AssetHandle unrelated = manager.Resolve("Assets/Materials/Unrelated.material").value_or(AssetHandle());
			REQUIRE(manager.GetDependencyGraph().GetDependencies(overBroken) == std::vector<AssetHandle>{ broken });
			const std::vector<AssetDiagnostic> errors = manager.GetErrorDiagnostics();
			REQUIRE(errors.size() == 2);
			CHECK(errors[0].Asset == unrelated); // in GetDiagnostics' order: Assets/Materials/ before Assets/Textures/
			CHECK(errors[1].Asset == broken);

			// A scene document whose box uses `materials` and whose world uses the environment.
			const auto scene = [sky](std::initializer_list<AssetHandle> materials)
			{
				Json box = Json::object();
				box["ID"] = "00000000000000b1";
				box["Name"] = "Box";
				box["Components"]["MeshRenderer"]["Mesh"] = BuiltinAssetHandles::CubeMesh.ToString();
				box["Components"]["MeshRenderer"]["Materials"] = Json::array();
				for (const AssetHandle handle : materials)
					box["Components"]["MeshRenderer"]["Materials"].push_back(handle.ToString());
				Json world = Json::object();
				world["ID"] = "00000000000000b2";
				world["Name"] = "World";
				world["Components"]["Environment"]["Environment"] = sky.ToString();
				Json document = Json::object();
				document["Entities"] = Json::array({ box, world });
				return document;
			};
			// Through a material, the texture in error; the unrelated material is not named.
			const std::vector<AssetDiagnostic> throughMaterial = manager.FindReferencedAssetErrors(scene({ overBroken, overGood }), nullptr);
			REQUIRE(throughMaterial.size() == 1);
			CHECK(throughMaterial.front().Asset == broken);
			CHECK(throughMaterial.front().Code == AssetImportFailedCode);
			// Directly, the material in error.
			const std::vector<AssetDiagnostic> direct = manager.FindReferencedAssetErrors(scene({ unrelated }), nullptr);
			REQUIRE(direct.size() == 1);
			CHECK(direct.front().Asset == unrelated);
			// A document that reaches no asset in error, its deferred environment bake included, names none.
			CHECK(manager.FindReferencedAssetErrors(scene({ overGood }), nullptr).empty());
			CHECK(manager.FindReferencedAssetErrors(Json::object(), nullptr).empty());
		}

		TEST_CASE("EditorAssetManager: FindReferencedAssetErrors names the source in error of a sub-asset a document references")
		{
			// World Tree brief 14 (§12.4): a scene references a glTF's mesh, a sub-asset, while an import failure is recorded on
			// the glTF, its source; the gate takes each sub-asset to its source.
			Test::AssetTestFixture fixture;
			EditorAssetManager& manager = fixture.GetManager();
			CopyGltfFixtures(fixture, { "Box.glb" });
			fixture.OpenProject(false);
			const AssetHandle box = manager.Resolve("Assets/Models/Box.glb").value_or(AssetHandle());
			REQUIRE(box.IsValid());
			REQUIRE(manager.Load(box).has_value());
			const AssetRecord* record = manager.GetRegistry().Find(box);
			REQUIRE(record != nullptr);
			const auto mesh = std::ranges::find(record->Metadata.SubAssets, AssetType::Mesh, &SubAssetEntry::Type);
			REQUIRE(mesh != record->Metadata.SubAssets.end());
			const AssetHandle meshHandle = mesh->Handle;

			// The glTF's source breaks: its reimport fails, and the sub-asset stays registered with its last good version.
			fixture.WriteProjectText("Assets/Models/Box.glb", "not a glTF");
			{
				const Test::ExpectLog failure(LogLevel::Error, "Assets/Models/Box.glb");
				REQUIRE(manager.Refresh().has_value());
			}
			REQUIRE(CountDiagnostics(manager, AssetImportFailedCode, box) == 1);
			Json entity = Json::object();
			entity["ID"] = "00000000000000b1";
			entity["Name"] = "Box";
			entity["Components"]["MeshRenderer"]["Mesh"] = meshHandle.ToString();
			Json document = Json::object();
			document["Entities"] = Json::array({ entity });
			const std::vector<AssetDiagnostic> errors = manager.FindReferencedAssetErrors(document, nullptr);
			REQUIRE(errors.size() == 1);
			CHECK(errors.front().Asset == box);
			CHECK(errors.front().Code == AssetImportFailedCode);
		}

		TEST_CASE("EditorAssetManager: only a material of its own source is presentation-only")
		{
			// World Tree brief 21 (§7.5 race rule 4's exception): a .material's main asset; a glTF's material is a sub-asset of
			// its prefab, published with its meshes, and every other type may reach the simulation.
			Test::AssetTestFixture fixture;
			EditorAssetManager& manager = fixture.GetManager();
			fixture.WriteProjectText("Assets/Red.material", R"({"Format": "Material", "Version": 2, "Roughness": 0.5})");
			fixture.WriteProjectFile("Assets/Wood.png", Test::MakeTestPng(4, 4, 1));
			CopyGltfFixtures(fixture, { "Box.glb" });
			fixture.OpenProject(false);
			const AssetHandle red = manager.Resolve("Assets/Red.material").value_or(AssetHandle());
			const AssetHandle wood = manager.Resolve("Assets/Wood.png").value_or(AssetHandle());
			const AssetHandle box = manager.Resolve("Assets/Models/Box.glb").value_or(AssetHandle());
			REQUIRE(manager.Load(box).has_value());
			const AssetRecord* record = manager.GetRegistry().Find(box);
			REQUIRE(record != nullptr);
			const auto material = std::ranges::find(record->Metadata.SubAssets, AssetType::Material, &SubAssetEntry::Type);
			REQUIRE(material != record->Metadata.SubAssets.end());

			CHECK(manager.IsPresentationOnly(red));
			CHECK_FALSE(manager.IsPresentationOnly(wood));
			CHECK_FALSE(manager.IsPresentationOnly(box));
			CHECK_FALSE(manager.IsPresentationOnly(material->Handle));
			CHECK_FALSE(manager.IsPresentationOnly(BuiltinAssetHandles::DefaultMaterial));
			CHECK_FALSE(manager.IsPresentationOnly(AssetHandle()));
		}

		TEST_CASE("EditorAssetManager: a material's change publishes while reloads are deferred, and every other change waits")
		{
			// World Tree brief 21 (§7.5 race rule 4's exception): the editor's write of a material and a change Refresh finds
			// publish a new version at once while a deterministic session defers reloads, while a changed leaf is reimported
			// only when the deferral ends. The pack that references the material (its dependent) publishes nothing new: its
			// cooked output names the material by handle.
			ImportCounts counts;
			Test::AssetTestFixture fixture;
			RegisterTestImporters(fixture, counts);
			EditorAssetManager& manager = fixture.GetManager();
			const auto materialText = [](double roughness)
			{
				return std::format(R"({{"Format": "Material", "Version": 2, "Roughness": {}}})", roughness);
			};
			const auto roughness = [&manager](AssetHandle handle)
			{
				const AssetRef<MaterialData> material = AssetCast<MaterialData>(manager.Load(handle).value_or(nullptr));
				return material != nullptr ? material->Roughness : -1.0f;
			};
			fixture.WriteProjectText("Assets/Red.material", materialText(0.25));
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(1));
			fixture.OpenProject(false);
			// The pack arrives after the material has its own .meta, so it references the material instead of claiming its
			// file as a dependency.
			fixture.WriteProjectText("Assets/Kit.pack", R"({"Files": ["Red.material"]})");
			REQUIRE(manager.Refresh().has_value());
			const AssetHandle red = manager.Resolve("Assets/Red.material").value_or(AssetHandle());
			const AssetHandle kit = manager.Resolve("Assets/Kit.pack").value_or(AssetHandle());
			const AssetHandle leaf = manager.Resolve("Assets/A.leaf").value_or(AssetHandle());
			REQUIRE(manager.Load(red).has_value());
			REQUIRE(manager.Load(kit).has_value());
			REQUIRE(manager.Load(leaf).has_value());
			REQUIRE(manager.GetDependencyGraph().GetDependents(red) == std::vector<AssetHandle>{ kit });
			std::vector<AssetHandle> reloaded;
			manager.SetReloadListener([&reloaded](AssetHandle source)
			{
				reloaded.push_back(source);
			});
			std::vector<VfsPath> heard;
			manager.SetExternalChangeListener([&heard](const AssetExternalChange& change)
			{
				heard.push_back(change.Path);
			});

			manager.SetReloadsDeferred(true);
			// The editor's writes (asset.setProperties' path): the material publishes, the leaf waits.
			REQUIRE(manager.GetWriter().Write(fixture.ProjectPath("Assets/Red.material"), AsBytes(materialText(0.5))).has_value());
			REQUIRE(manager.GetWriter().Write(fixture.ProjectPath("Assets/A.leaf"), AsBytes(MakeLeafText(2))).has_value());
			manager.WaitIdle();
			CHECK(manager.GetVersion(red) == 2);
			CHECK(roughness(red) == doctest::Approx(0.5));
			CHECK(manager.GetVersion(leaf) == 1);
			CHECK(manager.GetVersion(kit) == 1);
			CHECK(reloaded == std::vector<AssetHandle>{ red });

			// External changes that Refresh finds: the material is reimported and announced now, the leaf held.
			fixture.WriteProjectText("Assets/Red.material", materialText(0.75));
			fixture.WriteProjectText("Assets/A.leaf", MakeLeafText(3));
			const Result<AssetRefreshReport> refreshed = manager.Refresh();
			REQUIRE(refreshed.has_value());
			CHECK(refreshed->Changed == std::vector<AssetHandle>{ red });
			CHECK(refreshed->Deferred == std::vector<AssetHandle>{ leaf });
			CHECK(manager.GetVersion(red) == 3);
			CHECK(roughness(red) == doctest::Approx(0.75));
			CHECK(manager.GetVersion(leaf) == 1);
			CHECK(manager.GetVersion(kit) == 1);
			CHECK(heard == std::vector<VfsPath>{ fixture.ProjectPath("Assets/Red.material") });
			CHECK(reloaded == std::vector<AssetHandle>{ red, red });

			// The deferral ends: the leaf is reimported and its change announced.
			manager.SetReloadsDeferred(false);
			manager.WaitIdle();
			CHECK(manager.GetVersion(leaf) == 2);
			CHECK(ReadLeafValue(manager.Load(leaf).value_or(nullptr)) == 3);
			CHECK(manager.GetVersion(kit) == 1);
			CHECK(manager.GetVersion(red) == 3);
			CHECK(heard == std::vector<VfsPath>{ fixture.ProjectPath("Assets/Red.material"), fixture.ProjectPath("Assets/A.leaf") });
		}
	}

}
