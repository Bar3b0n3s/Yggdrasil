#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/Scene.h"
#include "Support/EditorTestFixture.h"

#include <nlohmann/json.hpp>

#include <format>
#include <map>
#include <string>
#include <string_view>
#include <utility>

// M69's validator case (Docs/Decisions/0093-m69-joints-ii.md decision 3D): PHYSICS_JOINT_INVALID's new subjects through
// project.validate. Its own file, since ProjectValidatorTests.cpp is at MSVC's section limit.

namespace Engine {

	static Json ParseJointsJson(std::string_view text)
	{
		Result<Json> json = JsonReader::Parse(text);
		REQUIRE(json.has_value());
		return std::move(*json);
	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("ProjectValidator: PHYSICS_JOINT_INVALID reports a coupling naming no hinge, a degenerate path and a pulley's crossed lengths")
		{
			Test::EditorTestFixture fixture("ValidatorJointsII");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			const auto addBody = [&scene](std::string_view name, std::string_view joint, std::string_view fields)
			{
				const Entity entity = scene.CreateEntity(name);
				const Json body = ParseJointsJson(R"({"Type":"Dynamic"})");
				REQUIRE(ComponentAccess::AddComponent(entity, "RigidBody", &body).has_value());
				REQUIRE(ComponentAccess::AddComponent(entity, "BoxCollider", nullptr).has_value());
				const Json value = ParseJointsJson(fields);
				REQUIRE(ComponentAccess::AddComponent(entity, joint, &value).has_value());
				return entity;
			};
			{
				SceneEdit edit(editor, "Joints");
				const Entity hinge = addBody("Hinge", "HingeJoint", R"({"Axis":[0,0,1]})");
				const Entity plain = scene.CreateEntity("Plain");
				const Entity gear = scene.CreateEntity("Gear");
				const Json gearFields = ParseJointsJson(std::format(R"({{"Hinge":"{}","ConnectedHinge":"{}"}})", plain.GetUUID().ToString(), hinge.GetUUID().ToString()));
				REQUIRE(ComponentAccess::AddComponent(gear, "GearJoint", &gearFields).has_value());
				static_cast<void>(addBody("Path", "PathJoint", R"({"Points":[{"Position":[0,0,0]},{"Position":[0.0001,0,0]}]})"));
				static_cast<void>(addBody("Pulley", "PulleyJoint", R"({"MinLength":3,"MaxLength":2})"));
				// Valid: a pulley's MaxLength of -1 above any MinLength (the length when it is made), and a two-point path.
				static_cast<void>(addBody("Formed", "PulleyJoint", R"({"MinLength":3,"MaxLength":-1})"));
				static_cast<void>(addBody("Rail", "PathJoint", "{}"));
				REQUIRE(edit.Commit().has_value());
			}
			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			std::map<std::string, const ProjectDiagnostic*> joints;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Code == PhysicsJointInvalidCode)
					joints.emplace(diagnostic.Entity, &diagnostic);
			}
			const auto check = [&scene, &joints](std::string_view path, std::string_view component, std::string_view field)
			{
				CAPTURE(path);
				const auto found = joints.find(scene.FindEntityByPath(path).GetUUID().ToString());
				REQUIRE(found != joints.end());
				const ProjectDiagnostic& diagnostic = *found->second;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Error);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Component == component);
				CHECK(diagnostic.Field == field);
			};
			check("/Gear", "GearJoint", "Hinge");
			check("/Path", "PathJoint", "Points");
			check("/Pulley", "PulleyJoint", "MinLength");
			CHECK(joints.size() == 3);
			CHECK_FALSE(joints.contains(scene.FindEntityByPath("/Formed").GetUUID().ToString()));
			CHECK_FALSE(joints.contains(scene.FindEntityByPath("/Rail").GetUUID().ToString()));
		}
	}

}
