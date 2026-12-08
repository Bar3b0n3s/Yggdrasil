#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/CameraLensValidation.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraLensComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/EditorTestFixture.h"
#include "Support/SceneTestFixture.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// M60's validator case (Docs/Decisions/0081-m60-photo-mode.md decision 3H; Scene/CameraLensValidation.h):
// RENDER_CAMERA_LENS_IGNORED. Its own file, since ProjectValidatorTests.cpp is at MSVC's section limit; the code lists' count
// and order stay there.

namespace Engine {

	namespace {

		Json ParseCameraLensValidatorJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		std::string DescribeCameraLensDiagnostics(const ValidationReport& report)
		{
			std::string text;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
			return text;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// M60 (decision 3H): depth of field on an orthographic camera is reported on DepthOfField, and any lens on a camera whose
		// CameraTarget path is Simple on the component; a perspective lens, an orthographic camera's vignette alone and a Full
		// target's lens are not.
		TEST_CASE("ProjectValidator: RENDER_CAMERA_LENS_IGNORED reports depth of field on an orthographic camera and a lens on a Simple camera target")
		{
			Test::EditorTestFixture fixture("ValidatorCameraLenses");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Lenses");
				const auto addCamera = [&scene](std::string_view name, std::string_view camera, std::string_view lens, std::string_view target)
				{
					Entity entity = scene.CreateEntity(name);
					const Json cameraValue = ParseCameraLensValidatorJson(camera);
					REQUIRE(ComponentAccess::AddComponent(entity, "Camera", &cameraValue).has_value());
					const Json lensValue = ParseCameraLensValidatorJson(lens);
					REQUIRE(ComponentAccess::AddComponent(entity, "CameraLens", &lensValue).has_value());
					if (target.empty())
						return;
					const Json targetValue = ParseCameraLensValidatorJson(target);
					REQUIRE(ComponentAccess::AddComponent(entity, "CameraTarget", &targetValue).has_value());
				};
				addCamera("Main", R"({"Primary":true})", R"({"DepthOfField":true})", "");
				addCamera("TopDown", R"({"Projection":"Orthographic"})", R"({"DepthOfField":true})", "");
				addCamera("Vignetted", R"({"Projection":"Orthographic"})", R"({"VignetteIntensity":0.5})", "");
				addCamera("Minimap", "{}", R"({"VignetteIntensity":0.5})", R"({"Path":"Simple"})");
				addCamera("Viewfinder", "{}", R"({"DepthOfField":true})", R"({"Path":"Full"})");
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeCameraLensDiagnostics(*report));
			std::vector<std::pair<std::string, std::string>> ignored;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != RenderCameraLensIgnoredCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Component == "CameraLens");
				ignored.emplace_back(scene.GetEntityPath(scene.FindEntityByID(*UUID::FromString(diagnostic.Entity))), diagnostic.Field);
			}
			std::ranges::sort(ignored);
			const std::vector<std::pair<std::string, std::string>> expected = { { "/Minimap", "" }, { "/TopDown", "DepthOfField" } };
			CHECK(ignored == expected);

			// A scene without a CameraLens reports nothing, and an orthographic Simple target is reported once.
			Test::SceneTestFixture other;
			Entity plain = other.GetScene().CreateEntity("Plain");
			plain.AddComponent<CameraComponent>(CameraComponent{ .Projection = ProjectionType::Orthographic });
			CHECK(FindCameraLensIssues(other.GetScene()).empty());
			plain.AddComponent<CameraTargetComponent>(CameraTargetComponent{ .Path = CameraTargetPath::Simple });
			plain.AddComponent<CameraLensComponent>(CameraLensComponent{ .DepthOfField = true });
			const std::vector<CameraLensSceneIssue> issues = FindCameraLensIssues(other.GetScene());
			REQUIRE(issues.size() == 1);
			CHECK(issues[0].Entity == plain.GetUUID());
			CHECK(issues[0].Field.empty());
		}
	}

}
