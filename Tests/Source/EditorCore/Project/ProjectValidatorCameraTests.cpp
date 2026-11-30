#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/ProjectSettingsCommand.h"
#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/CameraTargetValidation.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/EditorTestFixture.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// M52's validator cases (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3E; Scene/CameraTargetValidation.h):
// RENDER_CAMERA_TARGET_INVALID, RENDER_LAYER_UNKNOWN and the Primary cameras' rule that leaves target cameras out. Their own
// file, since ProjectValidatorTests.cpp is at MSVC's section limit (the lead's word on the W52.1 review); the code lists'
// count and order stay there.

namespace Engine {

	namespace {

		Json ParseCameraValidatorJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		const ProjectDiagnostic* FindCameraDiagnostic(const ValidationReport& report, std::string_view code)
		{
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
			{
				if (diagnostic.Code == code)
					return &diagnostic;
			}
			return nullptr;
		}

		std::string DescribeCameraDiagnostics(const ValidationReport& report)
		{
			std::string text;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
			return text;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3E; the W52.1 review's finding 1): the fixes
		// count the cameras CheckCameras counts, never a target camera. (a) A plain camera and a target camera, neither Primary:
		// the fix makes the plain one Primary. (b) A Primary target camera first, then two Primary plain cameras: the fix keeps
		// the first plain one, clears the second and leaves the target camera's Primary as it was.
		TEST_CASE("ProjectValidator: the Primary camera fixes leave target cameras out")
		{
			const auto primaryOf = [](EditorContext& editor, std::string_view path)
			{
				const Result<Json> camera = ComponentAccess::GetComponentJson(editor.GetScene().FindEntityByPath(path), "Camera");
				REQUIRE(camera.has_value());
				return (*camera)["Primary"] == Json(true);
			};
			const Json primary = ParseCameraValidatorJson(R"({"Primary":true})");
			{
				Test::EditorTestFixture fixture("ValidatorCameraFixNone");
				fixture.CreateAndOpenProject();
				fixture.CreateAndOpenScene();
				EditorContext& editor = fixture.GetEditor();
				{
					SceneEdit edit(editor, "Cameras");
					Entity main = editor.GetScene().CreateEntity("Main");
					REQUIRE(ComponentAccess::AddComponent(main, "Camera", nullptr).has_value());
					Entity map = editor.GetScene().CreateEntity("Map");
					REQUIRE(ComponentAccess::AddComponent(map, "Camera", nullptr).has_value());
					REQUIRE(ComponentAccess::AddComponent(map, "CameraTarget", nullptr).has_value());
					REQUIRE(edit.Commit().has_value());
				}
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
				REQUIRE(report.has_value());
				const ProjectDiagnostic* none = FindCameraDiagnostic(*report, SceneNoPrimaryCameraCode);
				REQUIRE(none != nullptr);
				CHECK(none->AutoFixable);
				const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = false, .IdsOrCodes = { none->Id } });
				REQUIRE(fixed.has_value());
				CHECK(fixed->Fixed == std::vector<std::string>{ none->Id });
				CHECK(FindCameraDiagnostic(fixed->After, SceneNoPrimaryCameraCode) == nullptr);
				CHECK(primaryOf(editor, "/Main"));
				CHECK_FALSE(primaryOf(editor, "/Map"));
			}
			{
				Test::EditorTestFixture fixture("ValidatorCameraFixMany");
				fixture.CreateAndOpenProject();
				fixture.CreateAndOpenScene();
				EditorContext& editor = fixture.GetEditor();
				{
					SceneEdit edit(editor, "Cameras");
					Entity target = editor.GetScene().CreateEntity("Target");
					REQUIRE(ComponentAccess::AddComponent(target, "Camera", &primary).has_value());
					REQUIRE(ComponentAccess::AddComponent(target, "CameraTarget", nullptr).has_value());
					for (const std::string_view name : { "A", "B" })
					{
						Entity camera = editor.GetScene().CreateEntity(std::string(name));
						REQUIRE(ComponentAccess::AddComponent(camera, "Camera", &primary).has_value());
					}
					REQUIRE(edit.Commit().has_value());
				}
				const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
				REQUIRE(report.has_value());
				const ProjectDiagnostic* many = FindCameraDiagnostic(*report, SceneMultiplePrimaryCamerasCode);
				REQUIRE(many != nullptr);
				const Result<FixReport> fixed = ProjectValidator::Fix(editor, ValidationScope::Scene, FixSelection{ .All = false, .IdsOrCodes = { many->Id } });
				REQUIRE(fixed.has_value());
				CHECK(fixed->Fixed == std::vector<std::string>{ many->Id });
				CHECK(FindCameraDiagnostic(fixed->After, SceneMultiplePrimaryCamerasCode) == nullptr);
				CHECK(FindCameraDiagnostic(fixed->After, SceneNoPrimaryCameraCode) == nullptr);
				CHECK(primaryOf(editor, "/A"));
				CHECK_FALSE(primaryOf(editor, "/B"));
				CHECK(primaryOf(editor, "/Target"));
			}
		}

		// M52 (Scene/CameraTargetValidation.h, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3E): a Primary
		// target camera, a raw image naming a camera without a target (or an entity without a camera) and one with both sources
		// are reported, one each; a valid target, a valid raw image and a dangling Camera (ENTITY_DANGLING_REFERENCE's) are not,
		// and the Primary rules leave the target camera out.
		TEST_CASE("ProjectValidator: RENDER_CAMERA_TARGET_INVALID reports a Primary target camera, a raw image's camera without a target and both sources set")
		{
			Test::EditorTestFixture fixture("ValidatorCameraTargets");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			std::string mapId;
			std::string mainId;
			std::string crateId;
			{
				SceneEdit edit(editor, "Targets");
				Entity main = scene.CreateEntity("Main");
				const Json primary = ParseCameraValidatorJson(R"({"Primary":true})");
				REQUIRE(ComponentAccess::AddComponent(main, "Camera", &primary).has_value());
				Entity map = scene.CreateEntity("Map");
				REQUIRE(ComponentAccess::AddComponent(map, "Camera", nullptr).has_value());
				REQUIRE(ComponentAccess::AddComponent(map, "CameraTarget", nullptr).has_value());
				Entity spy = scene.CreateEntity("Spy");
				REQUIRE(ComponentAccess::AddComponent(spy, "Camera", &primary).has_value());
				REQUIRE(ComponentAccess::AddComponent(spy, "CameraTarget", nullptr).has_value());
				Entity crate = scene.CreateEntity("Crate");
				Entity hud = scene.CreateEntity("Hud");
				REQUIRE(ComponentAccess::AddComponent(hud, "UiCanvas", nullptr).has_value());
				mapId = map.GetUUID().ToString();
				mainId = main.GetUUID().ToString();
				crateId = crate.GetUUID().ToString();
				const auto addImage = [&scene, &hud](std::string_view name, const std::string& value)
				{
					Entity image = scene.CreateEntity(name, hud);
					REQUIRE(ComponentAccess::AddComponent(image, "UiRect", nullptr).has_value());
					const Json raw = ParseCameraValidatorJson(value);
					REQUIRE(ComponentAccess::AddComponent(image, "UiRawImage", &raw).has_value());
				};
				addImage("Minimap", std::format(R"({{"Camera":"{}"}})", mapId));
				addImage("Mirror", std::format(R"({{"Camera":"{}"}})", mainId));
				addImage("Box", std::format(R"({{"Camera":"{}"}})", crateId));
				addImage("Doubled", std::format(R"({{"Camera":"{}","Texture":"{}"}})", mapId, BuiltinAssetHandles::WhiteTexture.ToString()));
				addImage("Lost", R"({"Camera":"00000000000052fe"})");
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeCameraDiagnostics(*report));
			std::vector<std::pair<std::string, std::string>> targets; // (entity path, field)
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				// The target camera is left out of the Primary rules: one Primary camera that can render remains.
				CHECK(diagnostic.Code != SceneMultiplePrimaryCamerasCode);
				CHECK(diagnostic.Code != SceneNoPrimaryCameraCode);
				if (diagnostic.Code != RenderCameraTargetInvalidCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.File == "Assets/Scenes/Main.scene");
				const ConstEntity entity = scene.FindEntityByID(*UUID::FromString(diagnostic.Entity));
				targets.emplace_back(scene.GetEntityPath(entity), diagnostic.Field);
			}
			std::ranges::sort(targets);
			const std::vector<std::pair<std::string, std::string>> expected = {
				{ "/Hud/Box", "Camera" },
				{ "/Hud/Doubled", "Texture" },
				{ "/Hud/Mirror", "Camera" },
				{ "/Spy", "" },
			};
			CHECK(targets == expected);
		}

		// M52 (decision 3E): a RenderLayer's undeclared name, and a CameraLayers' undeclared names in one finding naming each
		// once, against the project's RenderLayers.
		TEST_CASE("ProjectValidator: RENDER_LAYER_UNKNOWN reports a layer name the project does not declare")
		{
			Test::EditorTestFixture fixture("ValidatorRenderLayers");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			{
				Result<Scope<ProjectSettingsCommand>> command =
					ProjectSettingsCommand::CreateFromPatch(editor, ParseCameraValidatorJson(R"({"RenderLayers":{"Layers":["Default","Minimap"]}})"), "Set Layers");
				REQUIRE(command.has_value());
				REQUIRE(editor.Execute(std::move(*command)).has_value());
				REQUIRE(editor.GetProject().GetSettings().RenderLayers.Layers.size() == 2);
			}
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Layers");
				const auto addLayer = [&scene](std::string_view name, std::string_view layer)
				{
					Entity entity = scene.CreateEntity(name);
					const Json value = ParseCameraValidatorJson(std::format(R"({{"Layer":"{}"}})", layer));
					REQUIRE(ComponentAccess::AddComponent(entity, "RenderLayer", &value).has_value());
				};
				addLayer("Icons", "Minimap");
				addLayer("Radar", "Radar");
				addLayer("Plain", "Default");
				Entity camera = scene.CreateEntity("Camera");
				const Json primary = ParseCameraValidatorJson(R"({"Primary":true})");
				REQUIRE(ComponentAccess::AddComponent(camera, "Camera", &primary).has_value());
				const Json layers = ParseCameraValidatorJson(R"({"Layers":["Default","Sonar","Minimap","Sonar","Radar"]})");
				REQUIRE(ComponentAccess::AddComponent(camera, "CameraLayers", &layers).has_value());
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeCameraDiagnostics(*report));
			std::vector<std::pair<std::string, std::string>> unknown; // (entity path, component)
			std::string cameraMessage;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != RenderLayerUnknownCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				const ConstEntity entity = scene.FindEntityByID(*UUID::FromString(diagnostic.Entity));
				unknown.emplace_back(scene.GetEntityPath(entity), diagnostic.Component);
				if (diagnostic.Component == "CameraLayers")
					cameraMessage = diagnostic.Message;
			}
			std::ranges::sort(unknown);
			const std::vector<std::pair<std::string, std::string>> expected = {
				{ "/Camera", "CameraLayers" },
				{ "/Radar", "RenderLayer" },
			};
			CHECK(unknown == expected);
			// The camera's finding names each undeclared layer once, in its list's order.
			CHECK(cameraMessage.contains("'Sonar', 'Radar'"));
			CHECK_FALSE(cameraMessage.contains("Minimap"));
		}
	}

}
