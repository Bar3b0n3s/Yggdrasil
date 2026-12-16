#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsRopes.h"
#include "Engine/Scene/Scene.h"
#include "Support/EditorTestFixture.h"

#include <nlohmann/json.hpp>

#include <format>
#include <map>
#include <set>
#include <string>
#include <string_view>

// M70's validator case (Docs/Decisions/0094-m70-ropes.md decision 3I; Scene/PhysicsRopes.h): PHYSICS_ROPE_INVALID, and a Rope's
// unknown CollisionLayer under PHYSICS_UNKNOWN_LAYER. Its own file, since ProjectValidatorTests.cpp is at MSVC's section limit;
// the code lists' count and order stay there.

namespace Engine {

	namespace {

		Json ParseRopeValidatorJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		std::string DescribeRopeDiagnostics(const ValidationReport& report)
		{
			std::string text;
			for (const ProjectDiagnostic& diagnostic : report.Diagnostics)
				text += std::format("{} {} {} {}.{}: {}\n", diagnostic.File, diagnostic.Code, diagnostic.Entity, diagnostic.Component, diagnostic.Field,
					diagnostic.Message);
			return text;
		}

	}

	TEST_SUITE("EditorCore")
	{
		// A rope on an entity without a body (the subject "body", no field), one from a box to itself ("same", on ConnectedBody), one
		// longer than its MaxLength ("length", on Length), one on an undeclared layer (PHYSICS_UNKNOWN_LAYER on its CollisionLayer,
		// beside its RigidBody's on an undeclared Layer: the W70.3 session review's finding 8), and a good one from a static beam
		// to the box. The report's diagnostics carry the field the subject names.
		TEST_CASE("ProjectValidator: PHYSICS_ROPE_INVALID reports a rope without a body, with both ends on one body or with its Length outside its range")
		{
			Test::EditorTestFixture fixture("ValidatorRopes");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			const auto add = [](const Entity& entity, const std::string& components)
			{
				const Json values = ParseRopeValidatorJson(components);
				for (const auto& [component, fields] : values.items())
					REQUIRE(ComponentAccess::AddComponent(entity, component, &fields).has_value());
				return entity.GetUUID().ToString();
			};
			std::map<std::string, std::string> expected;
			{
				SceneEdit edit(editor, "Ropes");
				const Entity box = scene.CreateEntity("Box");
				const std::string boxId = add(box, R"({"RigidBody":{"Type":"Dynamic"},"BoxCollider":{}})");
				static_cast<void>(add(scene.CreateEntity("Beam"), std::format(R"({{"BoxCollider":{{}},"Rope":{{"ConnectedBody":"{}"}}}})", boxId)));
				expected[add(scene.CreateEntity("Loose"), R"({"Rope":{}})")] = "";
				const Entity self = scene.CreateEntity("Self");
				const std::string selfId = self.GetUUID().ToString();
				expected[add(self, std::format(R"({{"RigidBody":{{"Type":"Dynamic"}},"BoxCollider":{{}},"Rope":{{"ConnectedBody":"{}"}}}})", selfId))] =
					"ConnectedBody";
				expected[add(scene.CreateEntity("Long"), std::format(R"({{"BoxCollider":{{}},"Rope":{{"ConnectedBody":"{}","Length":200}}}})", boxId))] = "Length";
				REQUIRE(edit.Commit().has_value());
			}
			std::string layered;
			{
				SceneEdit edit(editor, "Layer");
				layered = add(scene.CreateEntity("Layered"), R"({"RigidBody":{"Type":"Dynamic","Layer":"Elsewhere"},"BoxCollider":{},"Rope":{"CollisionLayer":"Nowhere"}})");
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			INFO(DescribeRopeDiagnostics(*report));
			std::map<std::string, std::string> ropes;
			std::set<std::string> unknownLayers;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == PhysicsRopeInvalidCode)
				{
					CHECK(diagnostic.Severity == DiagnosticSeverity::Error);
					CHECK_FALSE(diagnostic.AutoFixable);
					CHECK(diagnostic.Component == "Rope");
					CHECK(ropes.emplace(diagnostic.Entity, diagnostic.Field).second);
				}
				if (diagnostic.Code == PhysicsUnknownLayerCode && diagnostic.Entity == layered)
					CHECK(unknownLayers.insert(diagnostic.Component + "." + diagnostic.Field).second);
			}
			CHECK(ropes == expected);
			CHECK(unknownLayers == std::set<std::string>{ "RigidBody.Layer", "Rope.CollisionLayer" });
		}
	}

}
