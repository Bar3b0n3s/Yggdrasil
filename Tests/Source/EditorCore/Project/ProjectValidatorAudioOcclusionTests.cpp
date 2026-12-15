#include "TestsPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/ProjectSettingsCommand.h"
#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Scene/AudioOcclusionValidation.h"
#include "Engine/Scene/Components/AudioOccluderComponent.h"
#include "Engine/Scene/Components/AudioPortalComponent.h"
#include "Engine/Scene/Components/AudioRoomComponent.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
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

// M72's validator case (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3H;
// Scene/AudioOcclusionValidation.h): AUDIO_OCCLUSION_UNKNOWN_LAYER, AUDIO_PORTAL_ONE_ROOM and AUDIO_OCCLUDER_NO_COLLIDER. Its own
// file, since ProjectValidatorTests.cpp is at MSVC's section limit; the code lists' count and order stay there. Gate 6's
// fixtures (Tests/Data/Validation/<CODE>/) run each code through the whole validator.

namespace Engine {

	namespace {

		Entity AddPlaced(Scene& scene, std::string_view name, const glm::vec3& position)
		{
			Entity entity = scene.CreateEntity(std::string(name));
			entity.Patch<TransformComponent>([&position](TransformComponent& transform)
			{
				transform.Translation = position;
			});
			return entity;
		}

	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("ProjectValidator: AUDIO_OCCLUSION_UNKNOWN_LAYER, AUDIO_PORTAL_ONE_ROOM and AUDIO_OCCLUDER_NO_COLLIDER name their settings and entities")
		{
			// The settings check: each unknown name of Layers in order, then each unknown key of LayerMaterials (sorted), at its
			// JSON pointer; a declared name reports nothing.
			const std::vector<std::string> physics = { "Default", "Walls", "Doors/Leaves" };
			const std::vector<AudioOcclusionLayerIssue> unknown =
				FindAudioOcclusionUnknownLayers(physics, { "Walls", "Wals", "Doors/Leaves", "Roof" }, { "Doors/Leaf", "Walls" });
			const std::vector<AudioOcclusionLayerIssue> expected = {
				{ .Name = "Wals", .Field = "Audio.Occlusion.Layers[1]", .Pointer = "/Audio/Occlusion/Layers/1" },
				{ .Name = "Roof", .Field = "Audio.Occlusion.Layers[3]", .Pointer = "/Audio/Occlusion/Layers/3" },
				{ .Name = "Doors/Leaf", .Field = "Audio.Occlusion.LayerMaterials.Doors/Leaf", .Pointer = "/Audio/Occlusion/LayerMaterials/Doors~1Leaf" },
			};
			CHECK(unknown == expected);
			CHECK(FindAudioOcclusionUnknownLayers(physics, {}, {}).empty());

			// The scene checks through the validator: a portal inside one room, a portal joining two rooms, a portal with both
			// sides outdoors and one with no depth; an occluder on a wall's collider, on a body's entity, on a trigger, on an
			// entity without a collider and on a Foliage's entity; only the trigger's and the loose one's are reported.
			Test::EditorTestFixture fixture("ValidatorAudioOcclusion");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			EditorContext& editor = fixture.GetEditor();
			Scene& scene = editor.GetScene();
			UUID inside{};
			UUID outdoors{};
			UUID flat{};
			UUID trigger{};
			UUID loose{};
			{
				SceneEdit edit(editor, "Rooms");
				AddPlaced(scene, "Hall", glm::vec3(0.0f, 0.0f, -10.0f)).AddComponent<AudioRoomComponent>();
				AddPlaced(scene, "Cellar", glm::vec3(0.0f, 0.0f, -20.2f)).AddComponent<AudioRoomComponent>();
				Entity middle = AddPlaced(scene, "Middle", glm::vec3(0.0f, 0.0f, -10.0f));
				middle.AddComponent<AudioPortalComponent>();
				inside = middle.GetUUID();
				AddPlaced(scene, "Door", glm::vec3(0.0f, 0.0f, -15.1f)).AddComponent<AudioPortalComponent>();
				Entity gate = AddPlaced(scene, "Gate", glm::vec3(100.0f, 0.0f, 0.0f));
				gate.AddComponent<AudioPortalComponent>();
				outdoors = gate.GetUUID();
				Entity slot = AddPlaced(scene, "Slot", glm::vec3(0.0f, 0.0f, -10.0f));
				slot.AddComponent<AudioPortalComponent>(AudioPortalComponent{ .HalfExtents = glm::vec3(0.5f, 1.0f, 0.0f) });
				flat = slot.GetUUID();

				Entity stone = AddPlaced(scene, "Stone", glm::vec3(50.0f, 0.0f, 0.0f));
				stone.AddComponent<BoxColliderComponent>();
				stone.AddComponent<AudioOccluderComponent>();
				Entity body = AddPlaced(scene, "Body", glm::vec3(60.0f, 0.0f, 0.0f));
				body.AddComponent<RigidBodyComponent>(RigidBodyComponent{ .Type = BodyType::Static });
				body.AddComponent<AudioOccluderComponent>(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Wood });
				Entity plank = scene.CreateEntity("Plank", body);
				plank.AddComponent<BoxColliderComponent>();
				Entity sensor = AddPlaced(scene, "Sensor", glm::vec3(70.0f, 0.0f, 0.0f));
				sensor.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .IsTrigger = true });
				sensor.AddComponent<AudioOccluderComponent>();
				trigger = sensor.GetUUID();
				Entity curtain = AddPlaced(scene, "Curtain", glm::vec3(80.0f, 0.0f, 0.0f));
				curtain.AddComponent<AudioOccluderComponent>(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Cloth });
				loose = curtain.GetUUID();
				// The W72.2 review's finding 2: a Foliage's AudioOccluder muffles through its instances' colliders, whose bodies
				// the session makes per cell.
				Entity hedge = AddPlaced(scene, "Hedge", glm::vec3(90.0f, 0.0f, 0.0f));
				hedge.AddComponent<FoliageComponent>();
				hedge.AddComponent<AudioOccluderComponent>(AudioOccluderComponent{ .Material = AudioOccluderMaterial::Cloth });
				REQUIRE(edit.Commit().has_value());
			}
			// The project's settings: an unknown occluding layer and an unknown layer material, on the project file.
			{
				Result<Json> patch = JsonReader::Parse(R"({"Audio":{"Occlusion":{"Layers":["Default","Wals"],"LayerMaterials":{"Roof":{}}}}})");
				REQUIRE(patch.has_value());
				Result<Scope<ProjectSettingsCommand>> command = ProjectSettingsCommand::CreateFromPatch(editor, *patch, "Set occlusion");
				REQUIRE(command.has_value());
				REQUIRE(editor.Execute(std::move(*command)).has_value());
			}
			const Result<ValidationReport> project = ProjectValidator::Validate(editor, ValidationScope::Project);
			REQUIRE(project.has_value());
			std::vector<std::string> subjects;
			for (const ProjectDiagnostic& diagnostic : project->Diagnostics)
			{
				if (diagnostic.Code != AudioOcclusionUnknownLayerCode)
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK(diagnostic.Entity.empty());
				CHECK(diagnostic.File == editor.GetProject().GetProjectFile().filename().generic_string());
				subjects.push_back(diagnostic.Field);
			}
			std::sort(subjects.begin(), subjects.end());
			CHECK(subjects == std::vector<std::string>{ "Audio.Occlusion.LayerMaterials.Roof", "Audio.Occlusion.Layers[1]" });

			const Result<ValidationReport> report = ProjectValidator::Validate(editor, ValidationScope::Scene);
			REQUIRE(report.has_value());
			std::vector<std::pair<std::string, std::string>> found;
			for (const ProjectDiagnostic& diagnostic : report->Diagnostics)
			{
				if (std::ranges::find(AudioOcclusionDiagnosticCodes, diagnostic.Code) == AudioOcclusionDiagnosticCodes.end())
					continue;
				CHECK(diagnostic.Severity == DiagnosticSeverity::Warning);
				CHECK_FALSE(diagnostic.AutoFixable);
				CHECK_FALSE(diagnostic.Message.empty());
				CHECK(diagnostic.Component == (diagnostic.Code == AudioPortalOneRoomCode ? "AudioPortal" : "AudioOccluder"));
				found.emplace_back(diagnostic.Code, diagnostic.Entity);
			}
			std::sort(found.begin(), found.end());
			std::vector<std::pair<std::string, std::string>> expectedFound = {
				{ std::string(AudioOccluderNoColliderCode), trigger.ToString() },
				{ std::string(AudioOccluderNoColliderCode), loose.ToString() },
				{ std::string(AudioPortalOneRoomCode), inside.ToString() },
				{ std::string(AudioPortalOneRoomCode), outdoors.ToString() },
				{ std::string(AudioPortalOneRoomCode), flat.ToString() },
			};
			std::sort(expectedFound.begin(), expectedFound.end());
			CHECK(found == expectedFound);
		}
	}

}
