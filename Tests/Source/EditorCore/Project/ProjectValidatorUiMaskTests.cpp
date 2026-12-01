#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiImageComponent.h"
#include "Engine/Scene/Components/UiMaskComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/UiMaskValidation.h"
#include "Support/EditorTestFixture.h"
#include "Support/SceneTestFixture.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// M58's validator case (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3G; Scene/UiMaskValidation.h):
// UI_MASK_INVALID. Its own file, since ProjectValidatorTests.cpp is at MSVC's section limit; the code lists' count and order
// stay there.

namespace Engine {

	namespace {

		Json ParseUiMaskValidatorJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		std::string DescribeUiMaskDiagnostics(const ValidationReport& report)
		{
			std::string text;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
			return text;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// M58 (decision 3G): an Image mask with no image to mask by (none, a UiImage without a sheet, a raw image without a
		// texture or showing a camera) is reported on its Shape; one over a raw image's texture, and the other shapes, are not.
		TEST_CASE("ProjectValidator: UI_MASK_INVALID reports an Image mask with no image to mask by")
		{
			Test::EditorTestFixture fixture("ValidatorUiMasks");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Masks");
				Entity canvas = scene.CreateEntity("Hud");
				REQUIRE(ComponentAccess::AddComponent(canvas, "UiCanvas", nullptr).has_value());
				const auto addMask = [&scene, &canvas](std::string_view name, std::string_view shape, std::string_view image, std::string_view imageValue)
				{
					Entity entity = scene.CreateEntity(name, canvas);
					REQUIRE(ComponentAccess::AddComponent(entity, "UiRect", nullptr).has_value());
					const Json mask = ParseUiMaskValidatorJson(std::format(R"({{"Shape":"{}"}})", shape));
					REQUIRE(ComponentAccess::AddComponent(entity, "UiMask", &mask).has_value());
					if (image.empty())
						return;
					const Json value = ParseUiMaskValidatorJson(imageValue);
					REQUIRE(ComponentAccess::AddComponent(entity, image, &value).has_value());
				};
				// The camera a raw image shows: a target camera (no Primary).
				Entity map = scene.CreateEntity("Map");
				REQUIRE(ComponentAccess::AddComponent(map, "Camera", nullptr).has_value());
				REQUIRE(ComponentAccess::AddComponent(map, "CameraTarget", nullptr).has_value());
				addMask("Bare", "Image", "", "");
				addMask("Plain", "Image", "UiImage", "{}");
				addMask("Blank", "Image", "UiRawImage", "{}");
				addMask("Minimap", "Image", "UiRawImage", std::format(R"({{"Camera":"{}"}})", map.GetUUID().ToString()));
				addMask("Round", "Ellipse", "", "");
				addMask("Box", "Rectangle", "UiImage", "{}");
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeUiMaskDiagnostics(*report));
			std::vector<std::string> masked;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != UiMaskInvalidCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Component == "UiMask");
				CHECK(diagnostic.Field == "Shape");
				masked.push_back(scene.GetEntityPath(scene.FindEntityByID(*UUID::FromString(diagnostic.Entity))));
			}
			std::ranges::sort(masked);
			const std::vector<std::string> expected = { "/Hud/Bare", "/Hud/Blank", "/Hud/Minimap", "/Hud/Plain" };
			CHECK(masked == expected);

			// A sheet or a raw image's texture gives the mask its alpha: FindUiMaskIssues reports nothing for either.
			Test::SceneTestFixture other;
			Entity hud = other.GetScene().CreateEntity("Hud");
			hud.AddComponent<UiCanvasComponent>();
			Entity textured = other.GetScene().CreateEntity("Textured", hud);
			textured.AddComponent<UiRectComponent>();
			textured.AddComponent<UiMaskComponent>(UiMaskComponent{ .Shape = UiMaskShape::Image });
			textured.AddComponent<UiRawImageComponent>(UiRawImageComponent{ .Texture = TypedAssetHandle<AssetType::Texture>(AssetHandle(0xdeadbeef)) });
			Entity sheeted = other.GetScene().CreateEntity("Sheeted", hud);
			sheeted.AddComponent<UiRectComponent>();
			sheeted.AddComponent<UiMaskComponent>(UiMaskComponent{ .Shape = UiMaskShape::Image, .ShowGraphic = false });
			sheeted.AddComponent<UiImageComponent>(UiImageComponent{ .Sheet = TypedAssetHandle<AssetType::SpriteSheet>(AssetHandle(0xfeedface)) });
			CHECK(FindUiMaskIssues(other.GetScene()).empty());
		}
	}

}
