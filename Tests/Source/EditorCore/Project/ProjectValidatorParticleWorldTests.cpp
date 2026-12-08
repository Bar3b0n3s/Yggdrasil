#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleWorldComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleWorldValidation.h"
#include "Engine/Scene/Scene.h"
#include "Support/EditorTestFixture.h"
#include "Support/SceneTestFixture.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// M61's validator case (Docs/Decisions/0082-m61-weather.md decision 3H; Scene/ParticleWorldValidation.h):
// PARTICLE_SUBEMITTER_INVALID. Its own file, since ProjectValidatorTests.cpp is at MSVC's section limit; the code lists' count
// and order stay there.

namespace Engine {

	namespace {

		Json ParseParticleWorldValidatorJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		std::string DescribeParticleWorldDiagnostics(const ValidationReport& report)
		{
			std::string text;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field, diagnostic.Message);
			return text;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// Decision 3H: a SubEmitter that holds no ParticleEmitter, or names the ParticleWorld's own entity, is reported on the
		// SubEmitter field; a null one and one naming another emitter are not.
		TEST_CASE("ProjectValidator: PARTICLE_SUBEMITTER_INVALID reports a sub-emitter without a ParticleEmitter, or the emitter itself")
		{
			Test::EditorTestFixture fixture("ValidatorParticleWorlds");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			{
				SceneEdit edit(editor, "Sub-emitters");
				Entity splash = scene.CreateEntity("Splash");
				REQUIRE(ComponentAccess::AddComponent(splash, "ParticleEmitter", nullptr).has_value());
				Entity rock = scene.CreateEntity("Rock");
				const auto addWorld = [&scene](std::string_view name, std::string_view subEmitter)
				{
					Entity entity = scene.CreateEntity(name);
					REQUIRE(ComponentAccess::AddComponent(entity, "ParticleEmitter", nullptr).has_value());
					const std::string target = subEmitter == "self" ? entity.GetUUID().ToString() : std::string(subEmitter);
					const Json world = ParseParticleWorldValidatorJson(target.empty() ? std::string("{}") : std::format(R"({{"SubEmitter":"{}"}})", target));
					REQUIRE(ComponentAccess::AddComponent(entity, "ParticleWorld", &world).has_value());
				};
				addWorld("Plain", "");
				addWorld("Spray", splash.GetUUID().ToString());
				addWorld("OnRock", rock.GetUUID().ToString());
				addWorld("Itself", "self");
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeParticleWorldDiagnostics(*report));
			std::vector<std::string> invalid;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code != ParticleSubemitterInvalidCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Component == "ParticleWorld");
				CHECK(diagnostic.Field == "SubEmitter");
				invalid.push_back(scene.GetEntityPath(scene.FindEntityByID(*UUID::FromString(diagnostic.Entity))));
			}
			std::ranges::sort(invalid);
			const std::vector<std::string> expected = { "/Itself", "/OnRock" };
			CHECK(invalid == expected);

			// A sub-emitter that is not in the scene is reported by FindParticleWorldIssues too (the validator's dangling reference
			// names it as well); a scene without a ParticleWorld reports nothing.
			Test::SceneTestFixture other;
			Entity lost = other.GetScene().CreateEntity("Lost");
			lost.AddComponent<ParticleEmitterComponent>();
			lost.AddComponent<ParticleWorldComponent>(ParticleWorldComponent{ .SubEmitter = UUID(0xdead) });
			const std::vector<ParticleWorldSceneIssue> issues = FindParticleWorldIssues(other.GetScene());
			REQUIRE(issues.size() == 1);
			CHECK(issues[0].Entity == lost.GetUUID());
			CHECK(issues[0].Code == ParticleSubemitterInvalidCode);
			Test::SceneTestFixture empty;
			empty.GetScene().CreateEntity("Bare").AddComponent<ParticleEmitterComponent>();
			CHECK(FindParticleWorldIssues(empty.GetScene()).empty());
		}
	}

}
