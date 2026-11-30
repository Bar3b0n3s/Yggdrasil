#include "TestsPCH.h"

#include "Engine/Scene/ComponentAccess.h"

#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/PlanarReflectionComponent.h"
#include "Engine/Scene/Components/PrefabInstanceComponent.h"
#include "Engine/Scene/Components/PrefabLinkComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Support/GlmApprox.h"
#include "Support/SceneTestFixture.h"

#include <nlohmann/json.hpp>

#include <limits>

namespace Engine {

	static Json ParseAccessJson(std::string_view text)
	{
		Result<Json> json = JsonReader::Parse(text);
		REQUIRE(json.has_value());
		return std::move(*json);
	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("ComponentAccess: components are added, read, patched and removed by name")
		{
			Test::SceneTestFixture fixture;
			const Entity entity = fixture.GetScene().CreateEntity("Ball");

			const Json initial = ParseAccessJson(R"({ "Mass": 3, "MotionQuality": "LinearCast" })");
			REQUIRE(ComponentAccess::AddComponent(entity, "RigidBody", &initial).has_value());
			REQUIRE(entity.HasComponent<RigidBodyComponent>());
			CHECK(entity.GetComponent<RigidBodyComponent>().Mass == 3.0f);
			CHECK(entity.GetComponent<RigidBodyComponent>().MotionQuality == MotionQuality::LinearCast);

			REQUIRE(ComponentAccess::PatchComponentJson(entity, "RigidBody", ParseAccessJson(R"({ "Friction": 0.8 })")).has_value());
			const Result<Json> json = ComponentAccess::GetComponentJson(entity, "RigidBody");
			REQUIRE(json.has_value());
			CHECK((*json)["Mass"] == 3);
			CHECK(JsonReader((*json)["Friction"]).ReadFloat().value_or(0.0f) == doctest::Approx(0.8f));

			REQUIRE(ComponentAccess::RemoveComponent(entity, "RigidBody").has_value());
			CHECK_FALSE(entity.HasComponent<RigidBodyComponent>());
		}

		TEST_CASE("ComponentAccess: unknown names fail with suggestions")
		{
			Test::SceneTestFixture fixture;
			const Entity entity = fixture.GetScene().CreateEntity("Ball");
			const Result<Json> unknown = ComponentAccess::GetComponentJson(entity, "RigidBdy");
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetCode() == ErrorCode::NotFound);
			CHECK(unknown.error().GetHint() == "did you mean 'RigidBody'?");

			const Result<Value> field = ComponentAccess::GetFieldValue(entity, "Transform", "Translaton");
			REQUIRE_FALSE(field.has_value());
			CHECK(field.error().GetCode() == ErrorCode::NotFound);
			CHECK(field.error().GetHint().find("Translation") != std::string::npos);

			const Status entityLevel = ComponentAccess::RemoveComponent(entity, "Name");
			REQUIRE_FALSE(entityLevel.has_value());
			CHECK(entityLevel.error().GetCode() == ErrorCode::InvalidArgument);
		}

		TEST_CASE("ComponentAccess: writes are validated and atomic")
		{
			Test::SceneTestFixture fixture;
			const Entity entity = fixture.GetScene().CreateEntity("Ball");
			const uint64_t revision = fixture.GetScene().GetRevision();

			const Status nan = ComponentAccess::SetFieldValue(entity, "Transform", "Translation",
				Value::FromVec3(glm::vec3(0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f)));
			REQUIRE_FALSE(nan.has_value());
			CHECK(nan.error().GetCode() == ErrorCode::Validation);

			const Json zeroScale = ParseAccessJson(R"({ "Translation": [1, 2, 3], "Scale": [1, 0, 1] })");
			const Status scale = ComponentAccess::PatchComponentJson(entity, "Transform", zeroScale);
			REQUIRE_FALSE(scale.has_value());
			CHECK(entity.GetComponent<TransformComponent>().Translation == glm::vec3(0.0f));
			CHECK(fixture.GetScene().GetRevision() == revision);
		}

		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): a PlanarReflection's Normal names the reflecting side,
		// so a zero one is refused on every write path and the component keeps its value; a tiny one is a direction, and the
		// other fields keep their ranges.
		TEST_CASE("ComponentAccess: a PlanarReflection refuses a zero Normal and fields out of their ranges")
		{
			Test::SceneTestFixture fixture;
			const Entity mirror = fixture.GetScene().CreateEntity("Mirror");
			REQUIRE(ComponentAccess::AddComponent(mirror, "PlanarReflection", nullptr).has_value());

			const Status zero = ComponentAccess::SetFieldValue(mirror, "PlanarReflection", "Normal", Value::FromVec3(glm::vec3(0.0f)));
			REQUIRE_FALSE(zero.has_value());
			CHECK(zero.error().GetCode() == ErrorCode::Validation);
			const Status patched = ComponentAccess::PatchComponentJson(mirror, "PlanarReflection", ParseAccessJson(R"({ "Normal": [0, 0, 0] })"));
			REQUIRE_FALSE(patched.has_value());
			CHECK(mirror.GetComponent<PlanarReflectionComponent>().Normal == glm::vec3(0.0f, 0.0f, 1.0f));
			const Entity other = fixture.GetScene().CreateEntity("Other");
			const Json added = ParseAccessJson(R"({ "Normal": [0, 0, 0] })");
			CHECK_FALSE(ComponentAccess::AddComponent(other, "PlanarReflection", &added).has_value());
			CHECK_FALSE(other.HasComponent<PlanarReflectionComponent>());

			REQUIRE(ComponentAccess::SetFieldValue(mirror, "PlanarReflection", "Normal", Value::FromVec3(glm::vec3(0.0f, 1.0e-30f, 0.0f))).has_value());
			CHECK(mirror.GetComponent<PlanarReflectionComponent>().Normal == glm::vec3(0.0f, 1.0e-30f, 0.0f));
			CHECK_FALSE(ComponentAccess::SetFieldValue(mirror, "PlanarReflection", "ResolutionScale", Value::FromFloat(0.2f)).has_value());
			CHECK_FALSE(ComponentAccess::SetFieldValue(mirror, "PlanarReflection", "ResolutionScale", Value::FromFloat(1.5f)).has_value());
			CHECK_FALSE(ComponentAccess::SetFieldValue(mirror, "PlanarReflection", "Offset", Value::FromFloat(20000.0f)).has_value());
			REQUIRE(ComponentAccess::SetFieldValue(mirror, "PlanarReflection", "ResolutionScale", Value::FromFloat(0.25f)).has_value());
			CHECK(mirror.GetComponent<PlanarReflectionComponent>().ResolutionScale == 0.25f);
		}

		TEST_CASE("ComponentAccess: whole-component writes replace every field and reject unknown members")
		{
			Test::SceneTestFixture fixture;
			const Entity entity = fixture.GetScene().CreateEntity("Ball");
			REQUIRE(ComponentAccess::AddComponent(entity, "RigidBody", nullptr).has_value());
			entity.Patch<RigidBodyComponent>([](RigidBodyComponent& body)
			{
				body.Friction = 0.9f;
			});

			REQUIRE(ComponentAccess::SetComponentJson(entity, "RigidBody", ParseAccessJson(R"({ "Mass": 2 })")).has_value());
			CHECK(entity.GetComponent<RigidBodyComponent>().Mass == 2.0f);
			CHECK(entity.GetComponent<RigidBodyComponent>().Friction == RigidBodyComponent{}.Friction); // reset to its default

			const uint64_t revision = fixture.GetScene().GetRevision();
			const Status unknown = ComponentAccess::SetComponentJson(entity, "RigidBody", ParseAccessJson(R"({ "Mas": 3 })"));
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetCode() == ErrorCode::Validation);
			const Status notObject = ComponentAccess::PatchComponentJson(entity, "RigidBody", ParseAccessJson("[1, 2]"));
			REQUIRE_FALSE(notObject.has_value());
			CHECK(notObject.error().GetCode() == ErrorCode::Validation);
			const Json number = ParseAccessJson("3");
			const Status addNotObject = ComponentAccess::AddComponent(entity, "BoxCollider", &number);
			REQUIRE_FALSE(addNotObject.has_value());
			CHECK(addNotObject.error().GetCode() == ErrorCode::Validation);
			CHECK_FALSE(entity.HasComponent<BoxColliderComponent>());
			CHECK(entity.GetComponent<RigidBodyComponent>().Mass == 2.0f);
			CHECK(fixture.GetScene().GetRevision() == revision); // nothing was written
		}

		TEST_CASE("ComponentAccess: absent components are reported and writes are tracked")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const Entity entity = scene.CreateEntity("Ball");

			const Result<Json> absent = ComponentAccess::GetComponentJson(entity, "RigidBody");
			REQUIRE_FALSE(absent.has_value());
			CHECK(absent.error().GetCode() == ErrorCode::NotFound);
			const Status removeAbsent = ComponentAccess::RemoveComponent(entity, "RigidBody");
			REQUIRE_FALSE(removeAbsent.has_value());
			CHECK(removeAbsent.error().GetCode() == ErrorCode::NotFound);
			const Status patchAbsent = ComponentAccess::PatchComponentJson(entity, "RigidBody", ParseAccessJson("{}"));
			REQUIRE_FALSE(patchAbsent.has_value());
			CHECK(patchAbsent.error().GetCode() == ErrorCode::NotFound);
			const Status addTwice = ComponentAccess::AddComponent(entity, "Transform", nullptr);
			REQUIRE_FALSE(addTwice.has_value());
			CHECK(addTwice.error().GetCode() == ErrorCode::InvalidState);

			scene.GetChangeTracker().Begin();
			const Value translationValue = Value::FromVec3(glm::vec3(1.0f, 2.0f, 3.0f));
			REQUIRE(ComponentAccess::SetFieldValue(entity, "Transform", "Translation", translationValue).has_value());
			REQUIRE(ComponentAccess::AddComponent(entity, "RigidBody", nullptr).has_value());
			const std::vector<EntityChange> changes = scene.GetChangeTracker().End();
			REQUIRE(changes.size() == 1);
			CHECK(changes[0].Components == std::vector<std::string>{ "Transform", "RigidBody" });
			CHECK(entity.GetComponent<TransformComponent>().Translation == glm::vec3(1.0f, 2.0f, 3.0f));

			const Result<Value> translation = ComponentAccess::GetFieldValue(entity, "Transform", "Translation");
			REQUIRE(translation.has_value());
			CHECK(translation->AsVec3() == glm::vec3(1.0f, 2.0f, 3.0f));
		}

		TEST_CASE("ComponentAccess: Requires, Excludes and UniquePerScene are enforced")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const Entity character = scene.CreateEntity("Character");
			REQUIRE(ComponentAccess::AddComponent(character, "CharacterController", nullptr).has_value());
			const Status excluded = ComponentAccess::AddComponent(character, "RigidBody", nullptr);
			REQUIRE_FALSE(excluded.has_value());
			CHECK(excluded.error().GetCode() == ErrorCode::InvalidState);

			const Entity first = scene.CreateEntity("Sky");
			const Entity second = scene.CreateEntity("Sky2");
			REQUIRE(ComponentAccess::AddComponent(first, "Environment", nullptr).has_value());
			const Status unique = ComponentAccess::AddComponent(second, "Environment", nullptr);
			REQUIRE_FALSE(unique.has_value());
			CHECK(unique.error().GetCode() == ErrorCode::InvalidState);

			const Status required = ComponentAccess::RemoveComponent(first, "Transform");
			REQUIRE_FALSE(required.has_value());
			CHECK(required.error().GetCode() == ErrorCode::InvalidState);
		}

		TEST_CASE("ComponentAccess: engine-maintained Hidden components are readable but never written")
		{
			Test::SceneTestFixture fixture;
			const Entity entity = fixture.GetScene().CreateEntity("Member");

			// A PrefabLink naming an arbitrary root, or a Prefab marker, would be a structural defect (§6).
			for (const std::string_view hidden : { std::string_view("PrefabLink"), std::string_view("Prefab") })
			{
				INFO(std::string(hidden));
				const Status added = ComponentAccess::AddComponent(entity, hidden, nullptr);
				REQUIRE_FALSE(added.has_value());
				CHECK(added.error().GetCode() == ErrorCode::InvalidArgument);
			}
			CHECK_FALSE(entity.HasComponent<PrefabLinkComponent>());
			CHECK_FALSE(entity.HasComponent<PrefabInstanceComponent>());

			// PrefabInstantiator adds them directly; by name they can then be read, but not removed or changed.
			entity.AddComponent<PrefabInstanceComponent>();
			CHECK(ComponentAccess::GetComponentJson(entity, "Prefab").has_value());
			const Status removed = ComponentAccess::RemoveComponent(entity, "Prefab");
			REQUIRE_FALSE(removed.has_value());
			CHECK(removed.error().GetCode() == ErrorCode::InvalidArgument);
			const Status patched = ComponentAccess::PatchComponentJson(entity, "Prefab", ParseAccessJson(R"({ "Overrides": [] })"));
			REQUIRE_FALSE(patched.has_value());
			CHECK(patched.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(entity.HasComponent<PrefabInstanceComponent>());
		}

		TEST_CASE("ComponentAccess: virtual Transform fields are read and written")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const Entity parent = scene.CreateEntity("Parent");
			const Entity child = scene.CreateEntity("Child", parent);
			parent.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 10.0f, 0.0f);
			});

			const Value worldPosition = Value::FromVec3(glm::vec3(1.0f, 12.0f, 0.0f));
			REQUIRE(ComponentAccess::SetFieldValue(child, "Transform", "WorldPosition", worldPosition).has_value());
			CHECK(Test::ApproxEqual(child.GetComponent<TransformComponent>().Translation, glm::vec3(1.0f, 2.0f, 0.0f)));

			const Result<Value> world = ComponentAccess::GetFieldValue(child, "Transform", "WorldPosition");
			REQUIRE(world.has_value());
			CHECK(Test::ApproxEqual(world->AsVec3(), glm::vec3(1.0f, 12.0f, 0.0f)));

			const Status readOnly = ComponentAccess::SetFieldValue(child, "Transform", "WorldScale", Value::FromVec3(glm::vec3(2.0f)));
			REQUIRE_FALSE(readOnly.has_value());
			CHECK(readOnly.error().GetCode() == ErrorCode::InvalidState);
		}

		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3A): SubScene's State and ActivationTick, the first
		// stored read-only fields of a script-visible component, are written by the engine only: every reflected write path that
		// would change one is refused, one that names its current value (a round trip of the component's JSON) writes the rest,
		// a write that omits it keeps it, and the loader and the engine's own writes set it.
		TEST_CASE("ComponentAccess: a write that would change a read-only field is refused, and the loader reads it")
		{
			Test::SceneTestFixture fixture;
			const Entity anchor = fixture.GetScene().CreateEntity("Landfall");
			const Json changed = ParseAccessJson(R"({ "State": "Loaded" })");
			CHECK(ComponentAccess::AddComponent(anchor, "SubScene", &changed).error().GetCode() == ErrorCode::InvalidState);
			CHECK_FALSE(anchor.HasComponent<SubSceneComponent>());
			const Json initial = ParseAccessJson(R"({ "LoadDistance": 50, "UnloadDistance": 70, "State": "Unloaded", "ActivationTick": 0 })");
			REQUIRE(ComponentAccess::AddComponent(anchor, "SubScene", &initial).has_value());
			anchor.Patch<SubSceneComponent>([](SubSceneComponent& subScene)
			{
				subScene.State = SubSceneState::Preparing;
				subScene.ActivationTick = 42;
			});

			CHECK(ComponentAccess::PatchComponentJson(anchor, "SubScene", ParseAccessJson(R"({ "ActivationTick": 7 })")).error().GetCode() == ErrorCode::InvalidState);
			CHECK(ComponentAccess::SetFieldValue(anchor, "SubScene", "State", Value::FromEnum(2)).error().GetCode() == ErrorCode::InvalidState);
			Result<Json> current = ComponentAccess::GetComponentJson(anchor, "SubScene");
			REQUIRE(current.has_value());
			(*current)["State"] = "Unloaded";
			CHECK(ComponentAccess::SetComponentJson(anchor, "SubScene", *current).error().GetCode() == ErrorCode::InvalidState);
			CHECK(anchor.GetComponent<SubSceneComponent>().State == SubSceneState::Preparing);

			// A round trip writes; an omitted read-only field keeps its value.
			(*current)["State"] = "Preparing";
			(*current)["LoadDistance"] = 60;
			REQUIRE(ComponentAccess::SetComponentJson(anchor, "SubScene", *current).has_value());
			REQUIRE(ComponentAccess::SetComponentJson(anchor, "SubScene", ParseAccessJson(R"({ "LoadDistance": 65, "UnloadDistance": 90 })")).has_value());
			REQUIRE(ComponentAccess::PatchComponentJson(anchor, "SubScene", ParseAccessJson(R"({ "UnloadDistance": 95 })")).has_value());
			const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
			CHECK(subScene.LoadDistance == 65.0f);
			CHECK(subScene.UnloadDistance == 95.0f);
			CHECK(subScene.State == SubSceneState::Preparing);
			CHECK(subScene.ActivationTick == 42);
			// A distance rule spans the fields: UnloadDistance below LoadDistance is refused.
			CHECK(ComponentAccess::PatchComponentJson(anchor, "SubScene", ParseAccessJson(R"({ "UnloadDistance": 10 })")).error().GetCode() == ErrorCode::Validation);

			// The loader reads them, so a saved anchor round-trips.
			const Result<Json> entity = SceneSerializer::EntityToJson(anchor);
			REQUIRE(entity.has_value());
			Test::SceneTestFixture other;
			LoadReport report;
			const Result<Entity> loaded = SceneSerializer::EntityFromJson(other.GetScene(), JsonReader(*entity), std::nullopt, {}, report);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK(loaded->GetComponent<SubSceneComponent>().State == SubSceneState::Preparing);
			CHECK(loaded->GetComponent<SubSceneComponent>().ActivationTick == 42);
		}
	}

}
