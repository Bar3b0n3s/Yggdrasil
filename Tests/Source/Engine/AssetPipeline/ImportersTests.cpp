#include "TestsPCH.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/IrradianceVolumeData.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Asset/ReplayData.h"
#include "Engine/AssetPipeline/Graph/GraphDocument.h"
#include "Engine/AssetPipeline/IAssetImporter.h"
#include "Engine/AssetPipeline/ImporterRegistry.h"
#include "Engine/AssetPipeline/Importers/EnvironmentImporter.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Mounts/NativeDirectoryMount.h"
#include "Engine/Core/Mounts/OverlayMount.h"
#include "Support/AssetTestFixture.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

#include <map>
#include <set>

// The cross-importer suite of Roadmap M6 (named after what it sweeps, CodeStyle §14): every importer over every asset
// fixture of the repository.

namespace Engine {

	namespace {

		// The XXH64 of every artifact of one import, in ImportResult order, plus the dependencies and diagnostic codes.
		struct ImportFingerprint
		{
			std::vector<std::pair<AssetHandle, uint64_t>> Artifacts;
			std::vector<AssetHandle> Dependencies;
			std::vector<std::string> DiagnosticCodes;

			bool operator==(const ImportFingerprint&) const = default;
		};

		Result<ImportFingerprint> ImportOnce(const IAssetImporter& importer, const VirtualFileSystem& vfs, const VfsPath& source,
			const VariantValue& settings, const TypeRegistry& registry, std::span<const ImportAssetLookupEntry> assets)
		{
			ENGINE_TRY_ASSIGN(const Buffer bytes, vfs.ReadFile(source));
			AssetMetadata metadata;
			metadata.Handle = AssetHandle(Hash64(0, source.GetPath()));
			metadata.Type = importer.GetMainType();
			metadata.Importer = std::string(importer.GetId());
			metadata.ImporterVersion = importer.GetVersion();
			metadata.Settings = settings;
			ImportContext context({
				.Vfs = &vfs,
				.SourcePath = source,
				.SourceBytes = bytes,
				.Settings = settings,
				.Registry = &registry,
				.Assets = assets,
				.EnvironmentBaker = nullptr,
				.ScriptDiagnostics = nullptr,
			});
			ENGINE_TRY_ASSIGN(const ImportResult result, importer.Import(context, metadata));
			ImportFingerprint fingerprint;
			for (const ImportedArtifact& artifact : result.Artifacts)
				fingerprint.Artifacts.emplace_back(artifact.Handle, XXH64(artifact.Cooked));
			fingerprint.Dependencies = result.Dependencies;
			for (const AssetDiagnostic& diagnostic : result.Diagnostics)
				fingerprint.DiagnosticCodes.push_back(diagnostic.Code);
			return fingerprint;
		}

	}

	TEST_SUITE("AssetPipeline")
	{
		TEST_CASE("Importers: importing twice gives identical hashes")
		{
			// The fixtures: Tests/Data/Assets (textures, materials, scenes, prefabs, the generated glTF files) as
			// project://Assets, so that the importers read their dependency files inside the asset root as in a project
			// (ImportContext::ReadDependency), and the engine's Resources (the Inter font and the sound effect presets) as
			// engine://.
			Test::AssetTestFixture fixture;
			VirtualFileSystem vfs;
			Result<Scope<NativeDirectoryMount>> data = NativeDirectoryMount::Create(Test::GetTestDataPath(), MountAccess::ReadOnly);
			REQUIRE_MESSAGE(data.has_value(), data.error().ToString());
			REQUIRE(vfs.Mount("project", CreateScope<OverlayMount>(std::move(*data))).has_value());
			Result<Scope<NativeDirectoryMount>> resources = NativeDirectoryMount::Create(Test::GetRepositoryRoot() / "Resources", MountAccess::ReadOnly);
			REQUIRE(resources.has_value());
			REQUIRE(vfs.Mount("engine", std::move(*resources)).has_value());
			// Extend the read-only fixture corpus in memory with script, replay and graph sources. The replay's lookup uses the
			// same stable source-path handles as ImportOnce, and exercises compiled expectations as well as the container.
			REQUIRE(vfs.WriteFileAtomic(Test::ParseVfsPath("project://Assets/Deterministic.luau"),
						   AsBytes("return Script.Define('Deterministic', { Fields = { Speed = Field.Number(2) } })"))
					.has_value());
			ReplayDocument replay;
			replay.Header.Scene = { AssetHandle(Hash64(0, "Assets/Scenes/Level.scene")), "Assets/Scenes/Level.scene" };
			replay.Header.EngineVersion = "1.0.0";
			replay.Header.Config = "Debug";
			replay.Expect.push_back({ .Tick = 0, .Luau = "return 2 ^ 1.5 > 2" });
			replay.FinalStateHash = "0123456789abcdef";
			const auto replayText = ReplayToText(replay);
			REQUIRE(replayText.has_value());
			REQUIRE(vfs.WriteFileAtomic(Test::ParseVfsPath("project://Assets/Deterministic.replay"), AsBytes(*replayText)).has_value());
			// M24 (Docs/Decisions/0035-m24-contract.md decision 9): a graph, whose import transpiles and compiles it, with a field.
			GraphDocument graph;
			graph.Name = "Deterministic";
			graph.Fields = { GraphField{ .Name = "Speed", .Kind = GraphValueKind::Number, .Default = VariantValue(Json(2)) } };
			graph.Nodes = { GraphNode{ .Id = 1, .Kind = "Event.OnStart" },
				GraphNode{ .Id = 2, .Kind = "Call.Log.Info", .Position = glm::vec2(240.0f, 0.0f), .Values = { { "Values", VariantValue(Json("Started")) } } } };
			graph.Links = { GraphLink{ .From = { .Node = 1, .Pin = "Then" }, .To = { .Node = 2, .Pin = "In" } } };
			const Result<std::string> graphText = GraphToText(graph, fixture.GetRegistry());
			REQUIRE_MESSAGE(graphText.has_value(), graphText.error().ToString());
			REQUIRE(vfs.WriteFileAtomic(Test::ParseVfsPath("project://Assets/Deterministic.graph"), AsBytes(*graphText)).has_value());
			// M26 (Docs/Decisions/0037-m26-contract.md decisions 8 and 20): the binary sources lighting.bake and the terrain
			// methods write, which have no file fixture (FormatFixturesTests' native importers): a 5 x 5 heightfield whose
			// samples all differ and a 2 x 2 x 2 irradiance volume whose coefficients all differ.
			HeightfieldData heightfield = MakeFlatHeightfield(5);
			for (size_t index = 0; index < heightfield.Heights.size(); ++index)
				heightfield.Heights[index] = static_cast<uint16_t>(index * 2711);
			REQUIRE(vfs.WriteFileAtomic(Test::ParseVfsPath("project://Assets/Deterministic.heightfield"), WriteHeightfieldSource(heightfield)).has_value());
			IrradianceVolumeData volume;
			volume.Size = glm::vec3(4.0f, 2.0f, 3.0f);
			volume.Probes.resize(static_cast<size_t>(volume.CountX) * volume.CountY * volume.CountZ);
			for (size_t probe = 0; probe < volume.Probes.size(); ++probe)
			{
				for (size_t coefficient = 0; coefficient < volume.Probes[probe].SH9.size(); ++coefficient)
					volume.Probes[probe].SH9[coefficient] = glm::vec3(static_cast<float>(probe), static_cast<float>(coefficient), 0.25f);
			}
			REQUIRE(vfs.WriteFileAtomic(Test::ParseVfsPath("project://Assets/Deterministic.irradiance"), WriteIrradianceVolumeSource(volume)).has_value());
			// M30 (Docs/Decisions/0045-m30-navigation.md decision 4): the binary source navigation.bake writes, a mesh of one
			// agent type over a square of two triangles in the costly area 1.
			NavMeshData navigation;
			navigation.InputHash = 0x5eedULL;
			navigation.AreaCosts = { 3.0f };
			NavMeshAgent& agent = navigation.Agents.emplace_back();
			agent.Name = "Deterministic";
			agent.TileCells = 0;
			NavMeshTile& tile = agent.Tiles.emplace_back();
			tile.VerticesPerPolygon = 3;
			tile.BoundsMax = glm::vec3(2.0f, 0.0f, 2.0f);
			tile.Vertices = { 0, 0, 0, 10, 0, 0, 10, 0, 10, 0, 0, 10 };
			tile.Polygons = { 0, 1, 2, NavMeshNullIndex, NavMeshNullIndex, 1, 0, 2, 3, 0, NavMeshNullIndex, NavMeshNullIndex };
			tile.Areas = { 1, 1 };
			tile.DetailMeshes = { 0, 3, 0, 1, 3, 3, 1, 1 };
			tile.DetailVertices = { 0, 0, 0, 2, 0, 0, 2, 0, 2, 0, 0, 0, 2, 0, 2, 0, 0, 2 };
			tile.DetailTriangles = { 0, 1, 2, NavMeshDetailBoundaryEdges, 0, 1, 2, NavMeshDetailBoundaryEdges };
			REQUIRE(ValidateNavMeshData(navigation).has_value());
			REQUIRE(vfs.WriteFileAtomic(Test::ParseVfsPath("project://Assets/Deterministic.navmesh"), WriteNavMeshSource(navigation)).has_value());

			std::vector<VfsPath> sources;
			for (const std::string_view root : { "project://Assets", "engine://Fonts", "engine://Audio" })
			{
				Result<std::vector<VfsEntry>> listed = vfs.List(Test::ParseVfsPath(root), true);
				REQUIRE_MESSAGE(listed.has_value(), listed.error().ToString());
				for (const VfsEntry& entry : *listed)
				{
					if (!entry.Info.IsDirectory && fixture.GetImporters().FindForExtension(entry.Path.GetExtension()) != nullptr)
						sources.push_back(entry.Path);
				}
			}

			std::vector<ImportAssetLookupEntry> assets;
			for (const VfsPath& source : sources)
			{
				const IAssetImporter* importer = fixture.GetImporters().FindForExtension(source.GetExtension());
				REQUIRE(importer != nullptr);
				assets.push_back({ .SourcePath = source, .Handle = AssetHandle(Hash64(0, source.GetPath())), .Type = importer->GetMainType() });
			}
			std::set<std::string> covered;
			for (const VfsPath& source : sources)
			{
				CAPTURE(source.ToString());
				const IAssetImporter* importer = fixture.GetImporters().FindForExtension(source.GetExtension());
				REQUIRE(importer != nullptr);
				VariantValue settings;
				if (!importer->GetSettingsTypeName().empty())
				{
					Result<VariantValue> defaults = fixture.GetManager().MergeImportSettings(importer->GetId(), VariantValue(), Json::object());
					REQUIRE_MESSAGE(defaults.has_value(), defaults.error().ToString());
					settings = *defaults;
				}
				// Fixtures meant to fail (the rejected glTF variants) fail the same way twice; the others must match exactly.
				const Result<ImportFingerprint> first = ImportOnce(*importer, vfs, source, settings, fixture.GetRegistry(), assets);
				const Result<ImportFingerprint> second = ImportOnce(*importer, vfs, source, settings, fixture.GetRegistry(), assets);
				REQUIRE(first.has_value() == second.has_value());
				if (first.has_value())
				{
					CHECK(*first == *second);
					CHECK_FALSE(first->Artifacts.empty());
					covered.insert(std::string(importer->GetId()));
				}
				else
				{
					CHECK(first.error().ToString() == second.error().ToString());
				}
			}

			// Every importer is covered by at least one fixture that imports. EnvironmentImporter imports only with a GPU baker
			// (§8.6), so its determinism is checked by the GPU test "EnvironmentImporter: bakes and cooks the Studio HDRI
			// deterministically" instead.
			for (const IAssetImporter* importer : fixture.GetImporters().GetImporters())
			{
				CAPTURE(std::string(importer->GetId()));
				if (importer->GetId() != EnvironmentImporter::Id)
					CHECK(covered.contains(std::string(importer->GetId())));
			}
		}
	}

}
