#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/DecalValidation.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/EditorTestFixture.h"
#include "Support/SceneTestFixture.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

// M59's validator case (Docs/Decisions/0080-m59-decals-and-trails.md decision 3H; Scene/DecalValidation.h):
// RENDER_DECAL_INVALID. Its own file, since ProjectValidatorTests.cpp is at MSVC's section limit; the code lists' count and
// order stay there.

namespace Engine {

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("ProjectValidator: RENDER_DECAL_INVALID reports a decal without a material and a scene with more than sixteen decal materials")
		{
			// project.validate reports a Decal and a DecalSet without a Material on their Material fields.
			Test::EditorTestFixture fixture("ValidatorDecals");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Decals");
				REQUIRE(ComponentAccess::AddComponent(scene.CreateEntity("Scorch"), "Decal", nullptr).has_value());
				REQUIRE(ComponentAccess::AddComponent(scene.CreateEntity("Tracks"), "DecalSet", nullptr).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			std::vector<std::string> reported;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != RenderDecalInvalidCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Field == "Material");
				reported.push_back(std::format("{} {}", scene.GetEntityPath(scene.FindEntityByID(*UUID::FromString(diagnostic.Entity))), diagnostic.Component));
			}
			std::ranges::sort(reported);
			CHECK(reported == std::vector<std::string>{ "/Scorch Decal", "/Tracks DecalSet" });

			// Sixteen materials are fine; a seventeenth is reported once, on the first entity that names it, and a decal sharing a
			// material counts it once. A scene without decals reports nothing.
			Test::SceneTestFixture other;
			CHECK(FindDecalIssues(other.GetScene()).empty());
			for (uint64_t index = 0; index < MaxDecalMaterials; ++index)
			{
				Entity entity = other.GetScene().CreateEntity(std::format("Decal{}", index));
				entity.AddComponent<DecalComponent>(DecalComponent{ .Material = TypedAssetHandle<AssetType::Material>(AssetHandle(0x500 + index)) });
			}
			Entity shared = other.GetScene().CreateEntity("Shared");
			shared.AddComponent<DecalSetComponent>(DecalSetComponent{ .Material = TypedAssetHandle<AssetType::Material>(AssetHandle(0x500)) });
			CHECK(FindDecalIssues(other.GetScene()).empty());
			Entity crowded = other.GetScene().CreateEntity("Crowded");
			crowded.AddComponent<DecalSetComponent>(DecalSetComponent{ .Material = TypedAssetHandle<AssetType::Material>(AssetHandle(0x600)) });
			other.GetScene().CreateEntity("Later").AddComponent<DecalComponent>(DecalComponent{ .Material = TypedAssetHandle<AssetType::Material>(AssetHandle(0x601)) });
			const std::vector<DecalSceneIssue> issues = FindDecalIssues(other.GetScene());
			REQUIRE(issues.size() == 1);
			CHECK(issues[0].Code == RenderDecalInvalidCode);
			CHECK(issues[0].Entity == crowded.GetUUID());
			CHECK(issues[0].Component == "DecalSet");
			CHECK(issues[0].Field == "Material");
		}
	}

}
