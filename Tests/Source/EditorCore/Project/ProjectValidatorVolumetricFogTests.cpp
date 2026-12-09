#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/VolumetricFogComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/VolumetricFogValidation.h"
#include "Support/EditorTestFixture.h"
#include "Support/SceneTestFixture.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// M64's validator case (Docs/Decisions/0086-m64-volumetric-light.md decision 3H; Scene/VolumetricFogValidation.h):
// RENDER_VOLUMETRIC_FOG_EMPTY. Its own file, since ProjectValidatorTests.cpp is at MSVC's section limit; the code lists' count
// and order stay there.

namespace Engine {

	namespace {

		Json ParseVolumetricFogValidatorJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		std::string DescribeVolumetricFogDiagnostics(const ValidationReport& report)
		{
			std::string text;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
			return text;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// Decision 3H: a VolumetricFog whose Fog has neither Density nor HeightDensity, or starts at or beyond the volume's
		// MaxDistance, is reported (on MaxDistance for the second); a Fog with either density within reach is not, nor is a scene
		// without a VolumetricFog. The scene holds one of each (both are unique per scene), validated with each set of fields.
		TEST_CASE("ProjectValidator: RENDER_VOLUMETRIC_FOG_EMPTY reports a volume whose Fog holds no medium within its reach")
		{
			Test::EditorTestFixture fixture("ValidatorVolumetricFog");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			UUID volumeId{};
			{
				SceneEdit edit(editor, "Volume");
				Entity entity = scene.CreateEntity("Volume");
				volumeId = entity.GetUUID();
				const Json fog = ParseVolumetricFogValidatorJson("{}");
				REQUIRE(ComponentAccess::AddComponent(entity, "Fog", &fog).has_value());
				REQUIRE(ComponentAccess::AddComponent(entity, "VolumetricFog", &fog).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			// The fields of the code's findings with the scene's one Fog's Density, HeightDensity and StartDistance and its
			// VolumetricFog's MaxDistance set as given.
			const auto validate = [&editor, &scene, volumeId](float density, float heightDensity, float start, float reach)
			{
				{
					SceneEdit edit(editor, "Volume fields");
					Entity entity = scene.FindEntityByID(volumeId);
					const Json fog = ParseVolumetricFogValidatorJson(
						std::format(R"({{"Density":{},"HeightDensity":{},"StartDistance":{}}})", density, heightDensity, start));
					REQUIRE(ComponentAccess::PatchComponentJson(entity, "Fog", fog).has_value());
					const Json volume = ParseVolumetricFogValidatorJson(std::format(R"({{"MaxDistance":{}}})", reach));
					REQUIRE(ComponentAccess::PatchComponentJson(entity, "VolumetricFog", volume).has_value());
					REQUIRE(edit.Commit().has_value());
				}
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
				REQUIRE(report.has_value());
				INFO(DescribeVolumetricFogDiagnostics(*report));
				std::vector<std::string> fields;
				for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
				{
					if (diagnostic.Code != RenderVolumetricFogEmptyCode)
						continue;
					CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
					CHECK_FALSE(diagnostic.AutoFixable);
					CHECK(diagnostic.Component == "VolumetricFog");
					CHECK(diagnostic.Entity == volumeId.ToString());
					fields.push_back(diagnostic.Field);
				}
				return fields;
			};
			using Fields = std::vector<std::string>;
			CHECK(validate(0.05f, 0.0f, 0.0f, 150.0f) == Fields{});
			CHECK(validate(0.0f, 0.2f, 0.0f, 150.0f) == Fields{});
			CHECK(validate(0.0f, 0.0f, 0.0f, 150.0f) == Fields{ "" });
			CHECK(validate(0.05f, 0.0f, 200.0f, 150.0f) == Fields{ "MaxDistance" });
			CHECK(validate(0.05f, 0.0f, 80.0f, 80.0f) == Fields{ "MaxDistance" });
			CHECK(validate(0.05f, 0.0f, 79.0f, 80.0f) == Fields{});

			// FindVolumetricFogIssues alone: a VolumetricFog without its Fog is the requirement's finding, not this code's; a scene
			// without a VolumetricFog reports nothing.
			Test::SceneTestFixture other;
			Entity orphan = other.GetScene().CreateEntity("Orphan");
			orphan.AddComponent<VolumetricFogComponent>();
			Entity thin = other.GetScene().CreateEntity("Thin");
			thin.AddComponent<FogComponent>(FogComponent{ .Density = 0.0f, .HeightDensity = 0.0f });
			thin.AddComponent<VolumetricFogComponent>();
			const std::vector<VolumetricFogSceneIssue> issues = FindVolumetricFogIssues(other.GetScene());
			REQUIRE(issues.size() == 1);
			CHECK(issues[0].Entity == thin.GetUUID());
			CHECK(issues[0].Code == RenderVolumetricFogEmptyCode);
			CHECK(issues[0].Field.empty());
			Test::SceneTestFixture plain;
			plain.GetScene().CreateEntity("Fogged").AddComponent<FogComponent>(FogComponent{ .Density = 0.0f });
			CHECK(FindVolumetricFogIssues(plain.GetScene()).empty());
		}
	}

}
