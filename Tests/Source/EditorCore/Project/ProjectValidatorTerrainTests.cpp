#include "TestsPCH.h"

#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TerrainValidation.h"
#include "Support/EditorTestFixture.h"
#include "Support/TestData.h"

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// M54's terrain checks of project.validate (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3K):
// TERRAIN_LAYER_UNWEIGHTED and TERRAIN_SURFACE_UNUSED on a scene the editor holds, beside ProjectValidatorTests.cpp, which is
// at MSVC's section limit.

namespace Engine {

	namespace {

		std::vector<const ProjectDiagnostic*> FindDiagnostics(const ValidationReport& report, std::string_view code)
		{
			std::vector<const ProjectDiagnostic*> found;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
			{
				if (diagnostic.Code == code)
					found.push_back(&diagnostic);
			}
			return found;
		}

		// The one diagnostic of `found` on `entity` (asserted): the report orders its findings by its own key, not the scene's.
		const ProjectDiagnostic& FindOn(const std::vector<const ProjectDiagnostic*>& found, const Entity& entity)
		{
			const ProjectDiagnostic* match = nullptr;
			for (const ProjectDiagnostic* diagnostic : found)
			{
				if (diagnostic->Entity == entity.GetUUID().ToString())
				{
					REQUIRE(match == nullptr);
					match = diagnostic;
				}
			}
			REQUIRE_MESSAGE(match != nullptr, entity.GetName());
			return *match;
		}

		std::string DescribeDiagnostics(const ValidationReport& report)
		{
			std::string text;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
			return text;
		}

		// A flat heightfield written into the open project and imported, as a Terrain's Heightfield.
		TypedAssetHandle<AssetType::Heightfield> WriteFlatHeightfield(EditorContext& editor)
		{
			const Result<VfsPath> path = VfsPath::Create("project", "Assets/Terrain/Ground.heightfield");
			REQUIRE(path.has_value());
			REQUIRE(editor.WriteProjectFile(*path, WriteHeightfieldSource(MakeFlatHeightfield(9))).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const std::optional<AssetHandle> handle = editor.GetAssets().Resolve("Assets/Terrain/Ground.heightfield");
			REQUIRE(handle.has_value());
			return TypedAssetHandle<AssetType::Heightfield>(*handle);
		}

		// A texture written into the open project with the Texture importer's `settings`, as a splat map.
		TypedAssetHandle<AssetType::Texture> WriteSplatMap(EditorContext& editor, std::string_view name, AssetHandle metaHandle, std::string_view settings)
		{
			const Result<Buffer> png = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Textures/Rgba.png"));
			REQUIRE(png.has_value());
			const Result<VfsPath> path = VfsPath::Create("project", std::format("Assets/Terrain/{}.png", name));
			REQUIRE(path.has_value());
			REQUIRE(editor.WriteProjectFile(*path, *png).has_value());
			const Result<VfsPath> meta = VfsPath::Create("project", std::format("Assets/Terrain/{}.png.meta", name));
			REQUIRE(meta.has_value());
			const std::string text = std::format(R"({{"Format": "AssetMeta", "Version": 1, "Handle": "{}", "Type": "Texture", "Importer": "Texture",
				"ImporterVersion": 2, "Settings": {{{}}}, "SubAssets": []}})",
				metaHandle.ToString(), settings);
			REQUIRE(editor.WriteProjectFile(*meta, AsBytes(text)).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const std::optional<AssetHandle> handle = editor.GetAssets().Resolve(std::format("Assets/Terrain/{}.png", name));
			REQUIRE(handle.has_value());
			return TypedAssetHandle<AssetType::Texture>(*handle);
		}

	}

	TEST_SUITE("EditorCore")
	{
		// M54 (decision 3K): layers 5 to 8 without a SplatMap2 never show and no cell takes them, and a SplatMap2 with at most
		// four layers weighs nothing: one TERRAIN_LAYER_UNWEIGHTED a Terrain, on Layers or on SplatMap2; four layers without a
		// second map, and five with one, report nothing.
		TEST_CASE("ProjectValidator: TERRAIN_LAYER_UNWEIGHTED reports layers no splat map weighs")
		{
			Test::EditorTestFixture fixture("ValidatorTerrainLayerUnweighted");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			const TypedAssetHandle<AssetType::Heightfield> heightfield = WriteFlatHeightfield(editor);
			const TypedAssetHandle<AssetType::Texture> splat2 = WriteSplatMap(editor, "Second", AssetHandle(0x7e54000000000001ull), R"("Usage": "Linear", "GenerateMips": false, "Compression": "None")");

			Entity five = editor.GetScene().CreateEntity("Five");
			TerrainComponent fiveLayers{ .Heightfield = heightfield };
			fiveLayers.Layers.resize(5);
			five.AddComponent<TerrainComponent>(fiveLayers);
			Entity four = editor.GetScene().CreateEntity("Four");
			TerrainComponent fourLayers{ .Heightfield = heightfield, .SplatMap2 = splat2 };
			fourLayers.Layers.resize(4);
			four.AddComponent<TerrainComponent>(fourLayers);
			Entity clean = editor.GetScene().CreateEntity("Clean");
			TerrainComponent cleanLayers{ .Heightfield = heightfield };
			cleanLayers.Layers.resize(4);
			clean.AddComponent<TerrainComponent>(cleanLayers);
			Entity weighed = editor.GetScene().CreateEntity("Weighed");
			TerrainComponent weighedLayers{ .Heightfield = heightfield, .SplatMap2 = splat2 };
			weighedLayers.Layers.resize(5);
			weighed.AddComponent<TerrainComponent>(weighedLayers);

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const std::vector<const ProjectDiagnostic*> found = FindDiagnostics(*report, TerrainLayerUnweightedCode);
			REQUIRE(found.size() == 2);
			const ProjectDiagnostic& fiveLayersFound = FindOn(found, five);
			CHECK(fiveLayersFound.Component == "Terrain");
			CHECK(fiveLayersFound.Field == "Layers");
			CHECK(fiveLayersFound.Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(fiveLayersFound.AutoFixable);
			CHECK(FindOn(found, four).Field == "SplatMap2");
			CHECK(FindDiagnostics(*report, TerrainSurfaceUnusedCode).empty());
		}

		// M54 (decision 3K): a layer that names a Surface on a Terrain without a TerrainCollider, or whose splat map is not a raw
		// data texture, gives no contact its surface: one TERRAIN_SURFACE_UNUSED a Terrain on Layers; a collider with raw maps,
		// and unnamed layers, report nothing.
		TEST_CASE("ProjectValidator: TERRAIN_SURFACE_UNUSED reports a layer surface no contact can use")
		{
			Test::EditorTestFixture fixture("ValidatorTerrainSurfaceUnused");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			const TypedAssetHandle<AssetType::Heightfield> heightfield = WriteFlatHeightfield(editor);
			const TypedAssetHandle<AssetType::Texture> raw = WriteSplatMap(editor, "Raw", AssetHandle(0x7e54000000000002ull), R"("Usage": "Linear", "GenerateMips": false, "Compression": "None")");
			const TypedAssetHandle<AssetType::Texture> colour = WriteSplatMap(editor, "Colour", AssetHandle(0x7e54000000000003ull), R"("Usage": "Color", "GenerateMips": false, "Compression": "None")");

			TerrainComponent named{ .Heightfield = heightfield, .SplatMap = raw };
			named.Layers.resize(2);
			named.Layers[1].Surface = "rock";
			Entity loose = editor.GetScene().CreateEntity("Loose");
			loose.AddComponent<TerrainComponent>(named);
			Entity colliding = editor.GetScene().CreateEntity("Colliding");
			colliding.AddComponent<TerrainComponent>(named);
			colliding.AddComponent<TerrainColliderComponent>();
			Entity painted = editor.GetScene().CreateEntity("Painted");
			TerrainComponent colourMap = named;
			colourMap.SplatMap = colour;
			painted.AddComponent<TerrainComponent>(colourMap);
			painted.AddComponent<TerrainColliderComponent>();
			Entity unnamed = editor.GetScene().CreateEntity("Unnamed");
			TerrainComponent plain{ .Heightfield = heightfield };
			plain.Layers.resize(2);
			unnamed.AddComponent<TerrainComponent>(plain);

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const std::vector<const ProjectDiagnostic*> found = FindDiagnostics(*report, TerrainSurfaceUnusedCode);
			REQUIRE(found.size() == 2);
			const ProjectDiagnostic& looseFound = FindOn(found, loose);
			CHECK(looseFound.Component == "Terrain");
			CHECK(looseFound.Field == "Layers");
			CHECK(looseFound.Severity == DiagnosticSeverity::Warning);
			CHECK(looseFound.Message.find("rock") != std::string::npos);
			CHECK(FindOn(found, painted).Field == "Layers");
			// The colour map is also TERRAIN_SPLAT_NOT_RAW, on its own field.
			const std::vector<const ProjectDiagnostic*> notRaw = FindDiagnostics(*report, TerrainSplatNotRawCode);
			REQUIRE(notRaw.size() == 1);
			CHECK(notRaw[0]->Entity == painted.GetUUID().ToString());
			CHECK(notRaw[0]->Field == "SplatMap");
		}
	}

}
