#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Scene/AnimatorIk.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/AutomationTestClient.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// M57's validator case (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3H; Scene/AnimatorIk.h):
// ANIMATION_IK_INVALID through project.validate's CheckAnimation, against the project's physics layers. Its own file, since
// ProjectValidatorTests.cpp is at MSVC's section limit; the code lists' count and order stay there.

namespace Engine {

	namespace {

		Json CallValidatorMethod(Test::AutomationFixture& setup, std::string_view method, const Json& params)
		{
			const Result<Json> result = setup.Call(method, params);
			INFO(method);
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			return *result;
		}

		Json ParseIkJson(std::string_view text)
		{
			Json json = Json::parse(text, nullptr, false);
			REQUIRE_FALSE(json.is_discarded());
			return json;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// Decision 3H: four instances of the generated IK rig (Tests/Data/Assets/Gltf/IkRig.gltf), each with an AnimatorIk on its
		// Armature that has one cause: a misspelt joint, a limb whose joints are no chain, a grounded limb without a Pelvis and a
		// probe layer the project does not declare; a fifth, clean one reports nothing. One Warning per entity, on the
		// AnimatorIk's field, not fixable.
		TEST_CASE("ProjectValidator: ANIMATION_IK_INVALID reports a missing joint, a broken chain, a limb without a pelvis and an unknown layer")
		{
			Test::AutomationFixture setup("ValidatorAnimatorIk");
			const std::filesystem::path models = setup.GetEditorFixture().GetProjectRoot() / "Assets/Models";
			const Result<Buffer> bytes = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Gltf/IkRig.gltf"));
			REQUIRE(bytes.has_value());
			REQUIRE(FileSystem::CreateDirectories(models).has_value());
			REQUIRE(FileSystem::WriteFileAtomic(models / "IkRig.gltf", *bytes).has_value());
			CallValidatorMethod(setup, "project.refreshAssets", Json::object());
			const std::vector<std::pair<std::string, std::string>> rigs = {
				{ "Misspelt", R"({"Limbs":[{"Root":"ThighL","Mid":"ShinL","Tip":"Fot"}]})" },
				{ "Crossed", R"({"Limbs":[{"Root":"ThighL","Mid":"ShinR","Tip":"FootR"}]})" },
				{ "Floating", R"({"Limbs":[{"Root":"ThighL","Mid":"ShinL","Tip":"FootL","Ground":true}]})" },
				{ "Layered", R"({"Limbs":[{"Root":"ThighL","Mid":"ShinL","Tip":"FootL","Ground":true}],"Ground":{"Pelvis":"Pelvis","Layers":["Dunes"]}})" },
				{ "Clean", R"({"Limbs":[{"Root":"ThighL","Mid":"ShinL","Tip":"FootL","Ground":true}],"Ground":{"Pelvis":"Pelvis","Layers":["Default"]},"LookAt":{"Head":"Head","Neck":"Neck"}})" },
			};
			for (const auto& [name, ik] : rigs)
			{
				static_cast<void>(
					CallValidatorMethod(setup, "prefab.instantiate", Json{ { "prefab", "Assets/Models/IkRig.gltf" }, { "name", name } }));
				CallValidatorMethod(setup, "entity.update",
					Json{ { "entity", std::format("/{}/Armature", name) }, { "components", Json{ { "AnimatorIk", ParseIkJson(ik) } } } });
			}
			EditorContext& editor = setup.GetEditor();
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			std::vector<std::pair<std::string, std::string>> found; // (entity path, field)
			std::string misspelt;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != AnimationIkInvalidCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Component == "AnimatorIk");
				const ConstEntity entity = editor.GetScene().FindEntityByID(*UUID::FromString(diagnostic.Entity));
				const std::string path = editor.GetScene().GetEntityPath(entity);
				found.emplace_back(path, diagnostic.Field);
				if (path == "/Misspelt/Armature")
					misspelt = diagnostic.Message;
			}
			std::ranges::sort(found);
			const std::vector<std::pair<std::string, std::string>> expected = {
				{ "/Crossed/Armature", "Limbs" },
				{ "/Floating/Armature", "Ground" },
				{ "/Layered/Armature", "Ground" },
				{ "/Misspelt/Armature", "Limbs" },
			};
			CHECK(found == expected);
			// The misspelt joint's finding suggests the close name.
			CHECK(misspelt.contains("'Fot'"));
			CHECK(misspelt.contains("FootL"));
		}
	}

}
