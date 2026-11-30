#include "TestsPCH.h"

#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/FoliageValidation.h"
#include "Engine/Scene/Scene.h"
#include "Support/EditorTestFixture.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The foliage checks of project.validate (M49, Docs/Decisions/0068-m49-scatter.md decision 3I): FOLIAGE_INVALID and
// FOLIAGE_OFF_TERRAIN on a scene the editor holds, beside ProjectValidatorTests.cpp, which is at MSVC's section limit.

namespace Engine {

	namespace {

		const ProjectDiagnostic* FindDiagnostic(const ValidationReport& report, std::string_view code)
		{
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
			{
				if (diagnostic.Code == code)
					return &diagnostic;
			}
			return nullptr;
		}

		std::string DescribeDiagnostics(const ValidationReport& report)
		{
			std::string text;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
			return text;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3I): a Foliage whose instances hold a layer past its Layers, or a layer
		// without a Mesh, is one FOLIAGE_INVALID warning on Foliage.Layers naming each such layer; a defined layer with a mesh
		// reports nothing.
		TEST_CASE("ProjectValidator: FOLIAGE_INVALID reports instances of a layer the Foliage does not define or that has no mesh")
		{
			Test::EditorTestFixture fixture("ValidatorFoliageInvalid");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto& editor = fixture.GetEditor();
			const Result<VfsPath> ground = VfsPath::Create("project", "Assets/Terrain/Ground.heightfield");
			REQUIRE(ground.has_value());
			REQUIRE(editor.WriteProjectFile(*ground, WriteHeightfieldSource(MakeFlatHeightfield(17))).has_value());
			// Three asset layers of one instance each at the flat surface: layer 0 has a mesh, layer 1 none, layer 2 is undefined.
			FoliageData instances;
			FoliageInstance instance;
			instance.Position = glm::vec3(4.0f, 0.0f, 4.0f);
			instances.Layers = { { instance }, { instance }, { instance } };
			const Result<VfsPath> meadow = VfsPath::Create("project", "Assets/Terrain/Meadow.foliage");
			REQUIRE(meadow.has_value());
			REQUIRE(editor.WriteProjectFile(*meadow, WriteFoliageSource(instances)).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const std::optional<AssetHandle> heightfield = editor.GetAssets().Resolve("Assets/Terrain/Ground.heightfield");
			const std::optional<AssetHandle> foliageAsset = editor.GetAssets().Resolve("Assets/Terrain/Meadow.foliage");
			REQUIRE(heightfield.has_value());
			REQUIRE(foliageAsset.has_value());
			Entity entity = editor.GetScene().CreateEntity("Meadow");
			TerrainComponent terrain;
			terrain.Heightfield = TypedAssetHandle<AssetType::Heightfield>(*heightfield);
			terrain.Size = glm::vec2(16.0f);
			entity.AddComponent<TerrainComponent>(terrain);
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(*foliageAsset);
			foliage.Layers.resize(2);
			foliage.Layers[0].Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			entity.AddComponent<FoliageComponent>(foliage);

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			std::vector<const ProjectDiagnostic*> found;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == FoliageInvalidCode)
					found.push_back(&diagnostic);
			}
			REQUIRE(found.size() == 1);
			const ProjectDiagnostic& invalid = *found.front();
			CHECK(invalid.Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(invalid.AutoFixable);
			CHECK(invalid.Component == "Foliage");
			CHECK(invalid.Field == "Layers");
			CHECK(invalid.Entity == entity.GetUUID().ToString());
			CHECK(invalid.Message.find("layer 1 (1 instance(s)) has no Mesh") != std::string::npos);
			CHECK(invalid.Message.find("layer 2 (1 instance(s)) is past its 2 layer(s)") != std::string::npos);
			CHECK(invalid.Message.find("layer 0") == std::string::npos);
			CHECK(FindDiagnostic(*report, FoliageOffTerrainCode) == nullptr);

			// Defining the layers with meshes clears the code.
			entity.Patch<FoliageComponent>([](FoliageComponent& component)
			{
				component.Layers.resize(3);
				for (FoliageLayer& layer : component.Layers)
					layer.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			});
			const Result<ValidationReport> fixed = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(fixed.has_value());
			CHECK(FindDiagnostic(*fixed, FoliageInvalidCode) == nullptr);
		}

		// M49 (decision 3I): instances a resculpt left more than 1 cm off the surface less their layer's SinkDepth, or outside
		// the terrain, are one FOLIAGE_OFF_TERRAIN warning on Foliage.Instances, counting them per layer, its hint naming Snap.
		TEST_CASE("ProjectValidator: FOLIAGE_OFF_TERRAIN reports instances a resculpt left off the surface")
		{
			Test::EditorTestFixture fixture("ValidatorFoliageOffTerrain");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto& editor = fixture.GetEditor();
			// A 17 x 17 heightfield over 16 x 16 metres, 8 m tall at the largest sample: raised to 4 m (half the samples' range)
			// for x >= 8 m, as a resculpt left it.
			HeightfieldData raised = MakeFlatHeightfield(17);
			for (uint32_t z = 0; z < 17; ++z)
			{
				for (uint32_t x = 8; x < 17; ++x)
					raised.Heights[x + 17 * z] = 32768;
			}
			const Result<VfsPath> ground = VfsPath::Create("project", "Assets/Terrain/Ground.heightfield");
			REQUIRE(ground.has_value());
			REQUIRE(editor.WriteProjectFile(*ground, WriteHeightfieldSource(raised)).has_value());
			// Layer 0 (SinkDepth 0.5): two instances placed on the flat ground before the resculpt at y -0.5, one on the low half
			// (still on its surface) and one on the raised half; one 1 m past the terrain's edge. Layer 1 (SinkDepth 0) on the
			// surface.
			FoliageData instances;
			FoliageInstance low;
			low.Position = glm::vec3(2.0f, -0.5f, 2.0f);
			FoliageInstance stranded;
			stranded.Position = glm::vec3(12.0f, -0.5f, 2.0f);
			FoliageInstance outside;
			outside.Position = glm::vec3(17.0f, -0.5f, 2.0f);
			FoliageInstance standing;
			standing.Position = glm::vec3(3.0f, 0.0f, 9.0f);
			instances.Layers = { { low, stranded, outside }, { standing } };
			CanonicalizeFoliageData(instances);
			const Result<VfsPath> meadow = VfsPath::Create("project", "Assets/Terrain/Meadow.foliage");
			REQUIRE(meadow.has_value());
			REQUIRE(editor.WriteProjectFile(*meadow, WriteFoliageSource(instances)).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			Entity entity = editor.GetScene().CreateEntity("Meadow");
			TerrainComponent terrain;
			terrain.Heightfield = TypedAssetHandle<AssetType::Heightfield>(editor.GetAssets().Resolve("Assets/Terrain/Ground.heightfield").value_or(AssetHandle()));
			terrain.Size = glm::vec2(16.0f);
			terrain.HeightScale = 8.0f;
			entity.AddComponent<TerrainComponent>(terrain);
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(editor.GetAssets().Resolve("Assets/Terrain/Meadow.foliage").value_or(AssetHandle()));
			foliage.Layers.resize(2);
			foliage.Layers[0].Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			foliage.Layers[0].SinkDepth = 0.5f;
			foliage.Layers[1].Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			entity.AddComponent<FoliageComponent>(foliage);

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* off = FindDiagnostic(*report, FoliageOffTerrainCode);
			REQUIRE(off != nullptr);
			CHECK(off->Severity == DiagnosticSeverity::Warning);
			CHECK_FALSE(off->AutoFixable);
			CHECK(off->Component == "Foliage");
			CHECK(off->Field == "Instances");
			CHECK(off->Message.find("2 of the 3 instance(s) of layer 0") != std::string::npos);
			CHECK(off->Message.find("layer 1") == std::string::npos);
			CHECK(off->Hint.find("Snap") != std::string::npos);
			CHECK(std::count_if(report->Diagnostics.begin(), report->Diagnostics.end(), [](const ProjectDiagnostic& diagnostic)
			{
				return diagnostic.Code == FoliageOffTerrainCode;
			}) == 1);
			CHECK(FindDiagnostic(*report, FoliageInvalidCode) == nullptr);
		}

		// The W49.2 CPU review (finding 4): a colliding Foliage's bodies are refused in play for an undeclared CollisionLayer
		// (PHYSICS_UNKNOWN_LAYER, its bodies on layer Default) and for colliders below the minimum size (PHYSICS_INVALID_SHAPE),
		// and project.validate reports both at edit time with the same codes (PhysicsValidation.h's promise).
		TEST_CASE("ProjectValidator: a colliding Foliage's undeclared layer and too small colliders are reported as play refuses them")
		{
			Test::EditorTestFixture fixture("ValidatorFoliagePhysics");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			auto& editor = fixture.GetEditor();
			const Result<VfsPath> ground = VfsPath::Create("project", "Assets/Terrain/Ground.heightfield");
			REQUIRE(ground.has_value());
			REQUIRE(editor.WriteProjectFile(*ground, WriteHeightfieldSource(MakeFlatHeightfield(17))).has_value());
			// One trunk at a millimetre's scale: its 0.5 m capsule is 0.5 mm across, below the 2 mm minimum.
			FoliageData instances;
			FoliageInstance instance;
			instance.Position = glm::vec3(4.0f, 0.0f, 4.0f);
			instance.Scale = 1.0e-3f;
			instances.Layers = { { instance } };
			const Result<VfsPath> grove = VfsPath::Create("project", "Assets/Terrain/Grove.foliage");
			REQUIRE(grove.has_value());
			REQUIRE(editor.WriteProjectFile(*grove, WriteFoliageSource(instances)).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const std::optional<AssetHandle> heightfield = editor.GetAssets().Resolve("Assets/Terrain/Ground.heightfield");
			const std::optional<AssetHandle> foliageAsset = editor.GetAssets().Resolve("Assets/Terrain/Grove.foliage");
			REQUIRE(heightfield.has_value());
			REQUIRE(foliageAsset.has_value());
			Entity entity = editor.GetScene().CreateEntity("Grove");
			TerrainComponent terrain;
			terrain.Heightfield = TypedAssetHandle<AssetType::Heightfield>(*heightfield);
			terrain.Size = glm::vec2(16.0f);
			entity.AddComponent<TerrainComponent>(terrain);
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(*foliageAsset);
			foliage.CollisionLayer = "Trees";
			foliage.Layers.resize(1);
			foliage.Layers[0].Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			foliage.Layers[0].Collider = FoliageCollider::Capsule;
			entity.AddComponent<FoliageComponent>(foliage);

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			INFO(DescribeDiagnostics(*report));
			const ProjectDiagnostic* layer = FindDiagnostic(*report, PhysicsUnknownLayerCode);
			REQUIRE(layer != nullptr);
			CHECK(layer->Severity == DiagnosticSeverity::Error);
			CHECK(layer->Entity == entity.GetUUID().ToString());
			CHECK(layer->Component == "Foliage");
			CHECK(layer->Field == "CollisionLayer");
			const ProjectDiagnostic* shape = FindDiagnostic(*report, PhysicsInvalidShapeCode);
			REQUIRE(shape != nullptr);
			CHECK(shape->Severity == DiagnosticSeverity::Error);
			CHECK(shape->Entity == entity.GetUUID().ToString());
			CHECK(shape->Component == "Foliage");
			CHECK(shape->Field == "Instances");

			// A declared layer and a trunk of a normal scale clear both; a Foliage without a colliding layer is not checked.
			instances.Layers[0][0].Scale = 1.0f;
			REQUIRE(editor.WriteProjectFile(*grove, WriteFoliageSource(instances)).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			entity.Patch<FoliageComponent>([](FoliageComponent& component)
			{
				component.CollisionLayer = "Default";
			});
			const Result<ValidationReport> fixed = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(fixed.has_value());
			INFO(DescribeDiagnostics(*fixed));
			CHECK(FindDiagnostic(*fixed, PhysicsUnknownLayerCode) == nullptr);
			CHECK(FindDiagnostic(*fixed, PhysicsInvalidShapeCode) == nullptr);
			// The W49.3 review (finding 3): a Mesh layer is checked by its mesh's bounds, no geometry built: the unit cube at
			// scale 1 collides, at a millimetre's scale it does not.
			entity.Patch<FoliageComponent>([](FoliageComponent& component)
			{
				component.Layers[0].Collider = FoliageCollider::Mesh;
			});
			const Result<ValidationReport> meshed = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(meshed.has_value());
			INFO(DescribeDiagnostics(*meshed));
			CHECK(FindDiagnostic(*meshed, PhysicsInvalidShapeCode) == nullptr);
			instances.Layers[0][0].Scale = 1.0e-3f;
			REQUIRE(editor.WriteProjectFile(*grove, WriteFoliageSource(instances)).has_value());
			REQUIRE(editor.GetAssets().Refresh().has_value());
			const Result<ValidationReport> tiny = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(tiny.has_value());
			const ProjectDiagnostic* tinyMesh = FindDiagnostic(*tiny, PhysicsInvalidShapeCode);
			REQUIRE(tinyMesh != nullptr);
			CHECK(tinyMesh->Field == "Instances");
			entity.Patch<FoliageComponent>([](FoliageComponent& component)
			{
				component.CollisionLayer = "Trees";
				component.Layers[0].Collider = FoliageCollider::None;
			});
			const Result<ValidationReport> visual = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(visual.has_value());
			CHECK(FindDiagnostic(*visual, PhysicsUnknownLayerCode) == nullptr);
			CHECK(FindDiagnostic(*visual, PhysicsInvalidShapeCode) == nullptr);
		}
	}

}
