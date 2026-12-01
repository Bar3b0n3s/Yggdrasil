#include "TestsPCH.h"

#include "Engine/Scene/Migrations.h"

#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Support/SceneTestFixture.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

namespace Engine {

	namespace {

		// A component at version 2 whose version 1 called its only field "Old".
		struct VersionedTestComponent
		{
			int32_t New = 0;
		};

	}

	// The migration of VersionedTestComponent from version 1 to 2: renames "Old" to "New".
	static Status RenameOldToNew(Json& component)
	{
		const auto old = component.find("Old");
		if (!component.is_object() || old == component.end())
		{
			ErrorLocation location;
			location.JsonPointer = std::string();
			return std::unexpected(
				Error(ErrorCode::Validation, "a version 1 'Versioned' component has the field 'Old'").WithLocation(std::move(location)));
		}
		Json value = *old;
		component.erase("Old");
		component["New"] = std::move(value);
		return {};
	}

	static Scope<TypeRegistry> CreateVersionedRegistry()
	{
		Scope<TypeRegistry> registry = CreateScope<TypeRegistry>();
		registry->Component<VersionedTestComponent>("Versioned", "A test component at version 2.")
			.Category("Core")
			.Version(2)
			.Migration(1, &RenameOldToNew)
			.Field("New", &VersionedTestComponent::New, "The field version 1 called 'Old'.");
		registry->Freeze();
		return registry;
	}

	static Json ParseJson(std::string_view text)
	{
		Result<Json> document = JsonReader::Parse(text);
		REQUIRE_MESSAGE(document.has_value(), (document ? std::string() : document.error().ToString()));
		return std::move(*document);
	}

	static std::vector<std::string> KeysOf(const Json& object)
	{
		std::vector<std::string> keys;
		for (auto member = object.begin(); member != object.end(); ++member)
			keys.push_back(member.key());
		return keys;
	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("Migrations: v0 fixture upgrades to v1")
		{
			const Result<std::string> legacy = Test::ReadTestDataText("Formats/Scene/v0.scene");
			const Result<std::string> golden = Test::ReadTestDataText("Formats/Scene/v0.upgraded.scene");
			REQUIRE(legacy.has_value());
			REQUIRE(golden.has_value());

			Test::SceneTestFixture setup;
			LoadReport report;
			REQUIRE(SceneSerializer::LoadFromString(setup.GetScene(), *legacy, LoadOptions{}, report).has_value());
			CHECK(report.FileVersion == 0);
			CHECK(report.Migrated);

			const Result<std::string> saved = SceneSerializer::SaveToString(setup.GetScene());
			REQUIRE(saved.has_value());
			CHECK(*saved == *golden);
		}

		// Docs/Decisions/0031-m20-contract.md decision 10: the golden fixture of the Prefab component's migration to version 2.
		// The file loads, migrated, and saves as the upgraded fixture: each override's PrefabEntityID a one-element Path, and
		// every PrefabLink with its additive OuterPrefabEntityID written as null.
		TEST_CASE("Migrations: PrefabInstanceV1 fixture upgrades to version 2")
		{
			const Result<std::string> legacy = Test::ReadTestDataText("Formats/Scene/PrefabInstanceV1.scene");
			const Result<std::string> golden = Test::ReadTestDataText("Formats/Scene/PrefabInstanceV1.upgraded.scene");
			REQUIRE(legacy.has_value());
			REQUIRE(golden.has_value());

			Test::SceneTestFixture setup;
			LoadReport report;
			const Status loaded = SceneSerializer::LoadFromString(setup.GetScene(), *legacy, LoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), (loaded ? std::string() : loaded.error().ToString()));
			CHECK(report.FileVersion == 1);
			CHECK(report.Migrated);

			const Result<std::string> saved = SceneSerializer::SaveToString(setup.GetScene());
			REQUIRE(saved.has_value());
			CHECK(*saved == *golden);
		}

		// Docs/Decisions/0031-m20-contract.md decision 17: the golden fixture of the Script component's migration to version 2.
		// The file loads, migrated, and saves as the upgraded fixture: every Script component a one-slot list (a version 1
		// component without its optional members gets their defaults written in its slot), and the instance's Script overrides
		// with it, a Field override naming slot 0's member and an AddComponent override's value a one-slot list.
		TEST_CASE("Migrations: ScriptV1 fixture upgrades to version 2")
		{
			const Result<std::string> legacy = Test::ReadTestDataText("Formats/Scene/ScriptV1.scene");
			const Result<std::string> golden = Test::ReadTestDataText("Formats/Scene/ScriptV1.upgraded.scene");
			REQUIRE(legacy.has_value());
			REQUIRE(golden.has_value());

			Test::SceneTestFixture setup;
			LoadReport report;
			const Status loaded = SceneSerializer::LoadFromString(setup.GetScene(), *legacy, LoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), (loaded ? std::string() : loaded.error().ToString()));
			CHECK(report.FileVersion == 1);
			CHECK(report.Migrated);

			const Result<std::string> saved = SceneSerializer::SaveToString(setup.GetScene());
			REQUIRE(saved.has_value());
			CHECK(*saved == *golden);
		}

		// M23 (C23.1, R-PLS; Docs/Decisions/0034-m23-contract.md decision 3, stream B): PointLight version 2 adds CastShadows
		// (false) between Range and SourceRadius, as SpotLight orders them; a version 1 component loads with it false and saves
		// as the upgraded fixture.
		TEST_CASE("Migrations: PointLightV1 fixture upgrades to version 2")
		{
			const Result<std::string> legacy = Test::ReadTestDataText("Formats/Scene/PointLightV1.scene");
			const Result<std::string> golden = Test::ReadTestDataText("Formats/Scene/PointLightV1.upgraded.scene");
			REQUIRE(legacy.has_value());
			REQUIRE(golden.has_value());

			Test::SceneTestFixture setup;
			LoadReport report;
			const Status loaded = SceneSerializer::LoadFromString(setup.GetScene(), *legacy, LoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), (loaded ? std::string() : loaded.error().ToString()));
			CHECK(report.FileVersion == 1);
			CHECK(report.Migrated);

			const Result<std::string> saved = SceneSerializer::SaveToString(setup.GetScene());
			REQUIRE(saved.has_value());
			CHECK(*saved == *golden);
		}

		// M26 (C26.1, R-AEX, R-LUT, R-TAA, R-SSR; Docs/Decisions/0037-m26-contract.md decision 12, stream X-A): PostProcess
		// version 2's one migration: the AntiAliasing enum replaces FxaaEnabled (false becomes None, true Fxaa) and the exposure,
		// LUT and SSR fields arrive with the defaults that render as version 1 did (the manual ExposureEV, no LUT, SSR off); a
		// version 1 component loads through it and saves as the upgraded fixture.
		TEST_CASE("Migrations: PostProcessV1 fixture upgrades to version 2")
		{
			const Result<std::string> legacy = Test::ReadTestDataText("Formats/Scene/PostProcessV1.scene");
			const Result<std::string> golden = Test::ReadTestDataText("Formats/Scene/PostProcessV1.upgraded.scene");
			REQUIRE(legacy.has_value());
			REQUIRE(golden.has_value());

			Test::SceneTestFixture setup;
			LoadReport report;
			const Status loaded = SceneSerializer::LoadFromString(setup.GetScene(), *legacy, LoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), (loaded ? std::string() : loaded.error().ToString()));
			CHECK(report.FileVersion == 1);
			CHECK(report.Migrated);

			const Result<std::string> saved = SceneSerializer::SaveToString(setup.GetScene());
			REQUIRE(saved.has_value());
			CHECK(*saved == *golden);
		}

		// M26 (C26.1's review; Docs/Decisions/0037-m26-contract.md decision 12, stream X-A): the prefab overrides that target a
		// PostProcess migrated from version 1 follow it, as M20's Script overrides do: a Field override of FxaaEnabled becomes
		// one of AntiAliasing with its value mapped (false None, true Fxaa), another field's override stays, and an
		// AddComponent override's value migrates as the component does. Otherwise an instance's FXAA override would be
		// dropped as stale and the instance render with FXAA. (Two PostProcess components in one document only exercise the
		// migration, which never checks UniquePerScene.)
		TEST_CASE("Migrations: prefab overrides of a version 1 PostProcess follow it to version 2")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Looks", "Seed": 0,
				"ComponentVersions": { "Prefab": 2, "PrefabLink": 1, "PostProcess": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Name": "Look", "Parent": null, "Active": true, "Tags": [],
				                "Components": {
				                  "Prefab": { "Prefab": "11d04163305d2e9f", "Overrides": [
				                    { "Path": ["55425a047af78945"], "Kind": "Field", "Component": "PostProcess", "Field": "FxaaEnabled", "Value": false },
				                    { "Path": ["55425a047af78946"], "Kind": "Field", "Component": "PostProcess", "Field": "FxaaEnabled", "Value": true },
				                    { "Path": ["55425a047af78945"], "Kind": "Field", "Component": "PostProcess", "Field": "ExposureEV", "Value": 2 },
				                    { "Path": ["55425a047af78947"], "Kind": "AddComponent", "Component": "PostProcess", "Field": "",
				                      "Value": { "ExposureEV": 0, "Tonemap": "AgX", "SsaoEnabled": false, "SsaoRadius": 0.5, "SsaoIntensity": 1,
				                                 "SsaoQuality": "Medium", "BloomEnabled": true, "BloomIntensity": 0.04, "FxaaEnabled": false } } ] },
				                  "PrefabLink": { "PrefabEntityID": "55425a047af78945", "InstanceRoot": "5e00000000000001", "OuterPrefabEntityID": null },
				                  "PostProcess": { "ExposureEV": 2, "Tonemap": "AgX", "SsaoEnabled": false, "SsaoRadius": 0.5, "SsaoIntensity": 1,
				                                   "SsaoQuality": "Medium", "BloomEnabled": true, "BloomIntensity": 0.04, "FxaaEnabled": false } } } ] })");
			LoadReport report;
			const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
			REQUIRE_MESSAGE(upgraded.has_value(), (upgraded ? std::string() : upgraded.error().ToString()));
			// The member `key` of `object`, or null when it has none (so a failed check never reads a missing member).
			const auto memberOf = [](const Json& object, const std::string& key)
			{
				const auto found = object.find(key);
				return found == object.end() ? Json() : *found;
			};
			CHECK(memberOf(document["ComponentVersions"], "PostProcess") == Json(2));
			const Json& component = document["Entities"][0]["Components"]["PostProcess"];
			CHECK_FALSE(component.contains("FxaaEnabled"));
			CHECK(memberOf(component, "AntiAliasing") == Json("None"));
			const Json& overrides = document["Entities"][0]["Components"]["Prefab"]["Overrides"];
			REQUIRE(overrides.size() == 4);
			CHECK(memberOf(overrides[0], "Field") == Json("AntiAliasing"));
			CHECK(memberOf(overrides[0], "Value") == Json("None"));
			CHECK(memberOf(overrides[1], "Field") == Json("AntiAliasing"));
			CHECK(memberOf(overrides[1], "Value") == Json("Fxaa"));
			CHECK(memberOf(overrides[2], "Field") == Json("ExposureEV"));
			CHECK(memberOf(overrides[2], "Value") == Json(2));
			const Json added = memberOf(overrides[3], "Value");
			CHECK_FALSE(added.contains("FxaaEnabled"));
			CHECK(memberOf(added, "AntiAliasing") == Json("None"));
			CHECK(memberOf(added, "BloomIntensity") == Json(0.04));
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3A, the owner's answer 6): Terrain version 2 adds
		// SplatMap2, CastShadows, ShadowLodOffset, TriplanarSlope and each layer's Triplanar, Surface, Friction and Restitution;
		// a version 1 terrain loads with CastShadows false (so it casts no shadows until its game sets it) and every other new
		// field at its default, and saves as the upgraded fixture.
		TEST_CASE("Migrations: TerrainV1 fixture upgrades to version 2, its terrains casting no shadows")
		{
			const Result<std::string> legacy = Test::ReadTestDataText("Formats/Scene/TerrainV1.scene");
			const Result<std::string> golden = Test::ReadTestDataText("Formats/Scene/TerrainV1.upgraded.scene");
			REQUIRE(legacy.has_value());
			REQUIRE(golden.has_value());

			Test::SceneTestFixture setup;
			LoadReport report;
			const Status loaded = SceneSerializer::LoadFromString(setup.GetScene(), *legacy, LoadOptions{}, report);
			REQUIRE_MESSAGE(loaded.has_value(), (loaded ? std::string() : loaded.error().ToString()));
			CHECK(report.FileVersion == 1);
			CHECK(report.Migrated);
			const Entity island = setup.GetScene().FindEntityByPath("/Island");
			REQUIRE(island);
			const TerrainComponent& terrain = island.GetComponent<TerrainComponent>();
			CHECK_FALSE(terrain.CastShadows);
			CHECK_FALSE(terrain.ReceiveShadows);
			CHECK(terrain.LodBias == 2.0f);
			CHECK_FALSE(terrain.SplatMap2.IsValid());
			CHECK(terrain.ShadowLodOffset == 0);
			CHECK(terrain.TriplanarSlope == 50.0f);
			REQUIRE(terrain.Layers.size() == 2);
			CHECK(terrain.Layers[1].Tiling == 3.0f);
			CHECK(terrain.Layers[1].Surface.empty());
			CHECK_FALSE(terrain.Layers[1].Triplanar);
			// A new terrain casts.
			CHECK(TerrainComponent{}.CastShadows);

			const Result<std::string> saved = SceneSerializer::SaveToString(setup.GetScene());
			REQUIRE(saved.has_value());
			CHECK(*saved == *golden);
		}

		// M54: an AddComponent override that adds a version 1 Terrain migrates as the component does (CastShadows false), so a
		// prefab instance's added terrain casts no shadows, as a migrated one in the scene; a Field override of a kept field stays.
		TEST_CASE("Migrations: prefab overrides that add a version 1 Terrain follow it to version 2")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Islands", "Seed": 0,
				"ComponentVersions": { "Prefab": 2, "PrefabLink": 1, "Terrain": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Name": "Island", "Parent": null, "Active": true, "Tags": [],
				                "Components": {
				                  "Prefab": { "Prefab": "11d04163305d2e9f", "Overrides": [
				                    { "Path": ["55425a047af78945"], "Kind": "Field", "Component": "Terrain", "Field": "LodBias", "Value": 2 },
				                    { "Path": ["55425a047af78946"], "Kind": "AddComponent", "Component": "Terrain", "Field": "",
				                      "Value": { "Heightfield": null, "Size": [16, 16], "HeightScale": 4, "Layers": [], "SplatMap": null,
				                                 "ReceiveShadows": true, "LodBias": 1 } } ] },
				                  "PrefabLink": { "PrefabEntityID": "55425a047af78945", "InstanceRoot": "5e00000000000001", "OuterPrefabEntityID": null },
				                  "Terrain": { "Heightfield": null, "Size": [16, 16], "HeightScale": 4, "Layers": [], "SplatMap": null,
				                               "ReceiveShadows": true, "LodBias": 2 } } } ] })");
			LoadReport report;
			const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
			REQUIRE_MESSAGE(upgraded.has_value(), (upgraded ? std::string() : upgraded.error().ToString()));
			CHECK(document["ComponentVersions"]["Terrain"] == Json(2));
			CHECK(document["Entities"][0]["Components"]["Terrain"]["CastShadows"] == Json(false));
			const Json& overrides = document["Entities"][0]["Components"]["Prefab"]["Overrides"];
			REQUIRE(overrides.size() == 2);
			CHECK(overrides[0]["Field"] == Json("LodBias"));
			CHECK(overrides[0]["Value"] == Json(2));
			CHECK(overrides[1]["Value"]["CastShadows"] == Json(false));
			CHECK(overrides[1]["Value"]["LodBias"] == Json(1));
		}

		// M26 (stream X-A): a version 1 PostProcess whose FxaaEnabled is not a boolean has no AntiAliasing to become, so the
		// upgrade refuses it at the field and leaves the document unchanged; a component without FxaaEnabled keeps its members
		// (its AntiAliasing takes the default, Fxaa, as version 1's absent FxaaEnabled took true), and a Field override whose
		// value cannot migrate stays for the reader to report.
		TEST_CASE("Migrations: a version 1 PostProcess FxaaEnabled that is not a boolean is refused at the field")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Json malformed = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Looks", "Seed": 0, "ComponentVersions": { "PostProcess": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Name": "Look", "Parent": null, "Active": true, "Tags": [],
				                "Components": { "PostProcess": { "ExposureEV": 1, "FxaaEnabled": "yes" } } } ] })");
			const Json before = malformed;
			LoadReport report;
			const Status refused = Migrations::UpgradeDocument(malformed, DocumentKind::Scene, *registry, report);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			CHECK(refused.error().GetLocation().JsonPointer == "/Entities/0/Components/PostProcess/FxaaEnabled");
			CHECK(malformed == before);

			Json absent = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Looks", "Seed": 0,
				"ComponentVersions": { "Prefab": 2, "PrefabLink": 1, "PostProcess": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Name": "Look", "Parent": null, "Active": true, "Tags": [],
				                "Components": {
				                  "Prefab": { "Prefab": "11d04163305d2e9f", "Overrides": [
				                    { "Path": ["55425a047af78945"], "Kind": "Field", "Component": "PostProcess", "Field": "FxaaEnabled", "Value": 3 } ] },
				                  "PrefabLink": { "PrefabEntityID": "55425a047af78945", "InstanceRoot": "5e00000000000001", "OuterPrefabEntityID": null },
				                  "PostProcess": { "ExposureEV": 1, "BloomEnabled": false } } } ] })");
			const Status upgraded = Migrations::UpgradeDocument(absent, DocumentKind::Scene, *registry, report);
			REQUIRE_MESSAGE(upgraded.has_value(), (upgraded ? std::string() : upgraded.error().ToString()));
			CHECK(absent["Entities"][0]["Components"]["PostProcess"] == ParseJson(R"({ "ExposureEV": 1, "BloomEnabled": false })"));
			Json& kept = absent["Entities"][0]["Components"]["Prefab"]["Overrides"][0];
			CHECK(kept["Field"] == Json("FxaaEnabled"));
			CHECK(kept["Value"] == Json(3));
		}

		// The Script overrides follow only the upgrade of the Script component itself: a document whose Script component is
		// at version 2 keeps its overrides as they are, whatever their Field.
		TEST_CASE("Migrations: prefab overrides of a current Script component are not rewritten")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Slots", "Seed": 0,
				"ComponentVersions": { "Prefab": 1, "PrefabLink": 1, "Script": 2 },
				"Entities": [ { "ID": "5e00000000000001", "Name": "Brick", "Parent": null, "Active": true, "Tags": [],
				                "Components": {
				                  "Prefab": { "Prefab": "11d04163305d2e9f", "Overrides": [
				                    { "PrefabEntityID": "55425a047af78945", "Kind": "Field", "Component": "Script", "Field": "Fields", "Value": { "Points": 3 } } ] },
				                  "PrefabLink": { "PrefabEntityID": "55425a047af78945", "InstanceRoot": "5e00000000000001" },
				                  "Script": { "Scripts": [] } } } ] })");
			LoadReport report;
			const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
			REQUIRE_MESSAGE(upgraded.has_value(), (upgraded ? std::string() : upgraded.error().ToString()));
			const Json& overrides = document["Entities"][0]["Components"]["Prefab"]["Overrides"];
			REQUIRE(overrides.size() == 1);
			CHECK(overrides[0]["Field"] == Json("Fields"));
			CHECK(document["Entities"][0]["Components"]["Script"] == ParseJson(R"({ "Scripts": [] })"));
		}

		// A version 1 Script component that is not an object fails its migration, located in the document; an AddComponent
		// override's value that is not one stays for the reader to report.
		TEST_CASE("Migrations: a version 1 Script component that is not an object is a located error")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Slots", "Seed": 0, "ComponentVersions": { "Script": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Components": { "Script": [ "44d04163305d2e9f" ] } } ] })");
			const Json original = document;
			LoadReport report;
			const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
			REQUIRE_FALSE(upgraded.has_value());
			CHECK(upgraded.error().GetCode() == ErrorCode::Validation);
			CHECK(upgraded.error().GetLocation().JsonPointer == std::string("/Entities/0/Components/Script"));
			CHECK(document == original);

			// The same shape as an AddComponent override's value is left as written: the upgrade succeeds and the reader
			// reports the value.
			Json overridden = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Slots", "Seed": 0,
				"ComponentVersions": { "Prefab": 2, "PrefabLink": 1, "Script": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Name": "Turret", "Parent": null, "Active": true, "Tags": [],
				                "Components": {
				                  "Prefab": { "Prefab": "11d04163305d2e9f", "Overrides": [
				                    { "Path": ["55425a047af78945"], "Kind": "AddComponent", "Component": "Script", "Field": "", "Value": [ "44d04163305d2e9f" ] } ] },
				                  "PrefabLink": { "PrefabEntityID": "55425a047af78945", "InstanceRoot": "5e00000000000001", "OuterPrefabEntityID": null },
				                  "Script": { "Script": "44d04163305d2e9f" } } } ] })");
			LoadReport overriddenReport;
			const Status kept = Migrations::UpgradeDocument(overridden, DocumentKind::Scene, *registry, overriddenReport);
			REQUIRE_MESSAGE(kept.has_value(), (kept ? std::string() : kept.error().ToString()));
			CHECK(overridden["Entities"][0]["Components"]["Prefab"]["Overrides"][0]["Value"] == ParseJson(R"([ "44d04163305d2e9f" ])"));
			CHECK(overridden["Entities"][0]["Components"]["Script"] == ParseJson(R"({ "Scripts": [ { "Script": "44d04163305d2e9f" } ] })"));
		}

		TEST_CASE("Migrations: the version 0 step renames Enabled and keys components by type")
		{
			Result<Json> document = JsonReader::Parse(R"({
				"Format": "Scene", "Version": 0, "Name": "Legacy", "Seed": 3,
				"Entities": [ { "ID": "5e00000000000001", "Name": "A", "Parent": null, "Enabled": false, "Tags": [],
				                "Components": [ { "Type": "Transform", "Translation": [1, 2, 3] }, { "Type": "Mystery", "X": 1 } ] } ]
			})");
			REQUIRE(document.has_value());
			REQUIRE(Migrations::UpgradeVersion0To1(*document).has_value());

			const Json& entity = (*document)["Entities"][0];
			CHECK((*document)["Version"] == 1);
			CHECK(entity["Active"] == false);
			CHECK_FALSE(entity.contains("Enabled"));
			CHECK(entity["Components"]["Transform"]["Translation"] == Json::array({ 1, 2, 3 }));
			CHECK_FALSE(entity["Components"]["Transform"].contains("Type"));
			CHECK(entity["Components"].contains("Mystery"));
			CHECK((*document)["ComponentVersions"]["Transform"] == 1);
			CHECK((*document)["ComponentVersions"]["Mystery"] == 1);
		}

		TEST_CASE("Migrations: a version 0 entity listing a component type twice is a located error")
		{
			Result<Json> document = JsonReader::Parse(R"({
				"Format": "Scene", "Version": 0, "Name": "Legacy", "Seed": 0,
				"Entities": [ { "ID": "5e00000000000001", "Name": "A", "Parent": null, "Enabled": true, "Tags": [],
				                "Components": [ { "Type": "Transform" }, { "Type": "Transform" } ] } ]
			})");
			REQUIRE(document.has_value());
			const Json original = *document;
			const Status status = Migrations::UpgradeVersion0To1(*document);
			REQUIRE_FALSE(status.has_value());
			CHECK(status.error().GetCode() == ErrorCode::Validation);
			CHECK(status.error().GetLocation().JsonPointer == "/Entities/0/Components/1/Type");
			CHECK(*document == original);
		}

		TEST_CASE("Migrations: newer documents and newer component versions are UnsupportedVersion")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Result<Json> newerFile =
				JsonReader::Parse(R"({ "Format": "Scene", "Version": 2, "Name": "F", "Seed": 0, "ComponentVersions": {}, "Entities": [] })");
			REQUIRE(newerFile.has_value());
			LoadReport report;
			const Status file = Migrations::UpgradeDocument(*newerFile, DocumentKind::Scene, *registry, report);
			REQUIRE_FALSE(file.has_value());
			CHECK(file.error().GetCode() == ErrorCode::UnsupportedVersion);

			Result<Json> newerComponent = JsonReader::Parse(R"({ "Format": "Scene", "Version": 1, "Name": "F", "Seed": 0,
				"ComponentVersions": { "Transform": 9 }, "Entities": [] })");
			REQUIRE(newerComponent.has_value());
			const Status component = Migrations::UpgradeDocument(*newerComponent, DocumentKind::Scene, *registry, report);
			REQUIRE_FALSE(component.has_value());
			CHECK(component.error().GetCode() == ErrorCode::UnsupportedVersion);
		}

		TEST_CASE("Migrations: a current document is left unchanged")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const Result<std::string> text = Test::ReadTestDataText("Scenes/Hierarchy.scene");
			REQUIRE(text.has_value());
			Result<Json> document = JsonReader::Parse(*text);
			REQUIRE(document.has_value());
			const Json original = *document;
			LoadReport report;
			REQUIRE(Migrations::UpgradeDocument(*document, DocumentKind::Scene, *registry, report).has_value());
			CHECK(*document == original);
			CHECK(report.FileVersion == 1);
			CHECK_FALSE(report.Migrated);
		}

		TEST_CASE("Migrations: component migrations upgrade the component on every entity and record its new version")
		{
			const Scope<TypeRegistry> registry = CreateVersionedRegistry();
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "V", "Seed": 0,
				"ComponentVersions": { "Versioned": 1, "Mystery": 4 },
				"Entities": [ { "ID": "5e00000000000001", "Components": { "Versioned": { "Old": 5 }, "Mystery": { "Old": 1 } } },
				              { "ID": "5e00000000000002", "Components": {} },
				              { "ID": "5e00000000000003", "Components": { "Versioned": { "Old": 7 } } } ] })");
			LoadReport report;
			const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
			REQUIRE_MESSAGE(upgraded.has_value(), (upgraded ? std::string() : upgraded.error().ToString()));
			CHECK(report.FileVersion == 1);
			CHECK(report.Migrated);
			CHECK(document["ComponentVersions"]["Versioned"] == 2);
			CHECK(document["ComponentVersions"]["Mystery"] == 4); // unknown components are left to the serializer
			CHECK(document["Entities"][0]["Components"]["Versioned"] == ParseJson(R"({ "New": 5 })"));
			CHECK(document["Entities"][0]["Components"]["Mystery"] == ParseJson(R"({ "Old": 1 })"));
			CHECK(document["Entities"][2]["Components"]["Versioned"] == ParseJson(R"({ "New": 7 })"));
		}

		// Docs/Decisions/0031-m20-contract.md decision 10 (PrefabInstance version 2): an override names its target by a path,
		// so version 1's single PrefabEntityID becomes a one-element Path at the same place, everything else unchanged.
		TEST_CASE("Migrations: a Prefab component at version 1 migrates each override's PrefabEntityID to a one-element Path")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Bricks", "Seed": 0,
				"ComponentVersions": { "Prefab": 1, "PrefabLink": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Name": "Brick", "Parent": null, "Active": true, "Tags": [],
				                "Components": {
				                  "Prefab": { "Prefab": "11d04163305d2e9f", "Overrides": [
				                    { "PrefabEntityID": "55425a047af78945", "Kind": "Field", "Component": "Script", "Field": "Fields", "Value": { "Points": 3 } },
				                    { "PrefabEntityID": "55425a047af78945", "Kind": "EntityKey", "Component": "", "Field": "Name", "Value": "Brick" } ] },
				                  "PrefabLink": { "PrefabEntityID": "55425a047af78945", "InstanceRoot": "5e00000000000001" } } } ] })");
			LoadReport report;
			const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
			REQUIRE_MESSAGE(upgraded.has_value(), (upgraded ? std::string() : upgraded.error().ToString()));
			CHECK(report.Migrated);
			CHECK(document["ComponentVersions"]["Prefab"] == 2);
			const Json& overrides = document["Entities"][0]["Components"]["Prefab"]["Overrides"];
			REQUIRE(overrides.size() == 2);
			CHECK(overrides[0] == ParseJson(R"({ "Path": ["55425a047af78945"], "Kind": "Field", "Component": "Script", "Field": "Fields", "Value": { "Points": 3 } })"));
			CHECK(KeysOf(overrides[1]) == std::vector<std::string>{ "Path", "Kind", "Component", "Field", "Value" });
			CHECK(overrides[1]["Path"] == ParseJson(R"(["55425a047af78945"])"));
			// PrefabLink stays at version 1; its additive key needs no migration (a missing key reads as its default).
			CHECK(document["ComponentVersions"]["PrefabLink"] == 1);
		}

		// Docs/Decisions/0031-m20-contract.md decisions 17 and 19 (Script version 2, S-MULTI): the Script component becomes
		// an ordered list of slots, so version 1's one script is the list's only slot, unchanged inside it; and the prefab
		// overrides that target the Script component follow it in the same upgrade, whatever the Prefab component's version:
		// a Field override names slot 0's member, and an AddComponent override's value becomes a one-slot list.
		TEST_CASE("Migrations: a Script component at version 1 becomes a one-slot list, its prefab overrides with it")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "Slots", "Seed": 0,
				"ComponentVersions": { "Prefab": 1, "PrefabLink": 1, "Script": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Name": "Brick", "Parent": null, "Active": true, "Tags": [],
				                "Components": {
				                  "Prefab": { "Prefab": "11d04163305d2e9f", "Overrides": [
				                    { "PrefabEntityID": "55425a047af78945", "Kind": "Field", "Component": "Script", "Field": "Fields", "Value": { "Points": 3 } },
				                    { "PrefabEntityID": "55425a047af78945", "Kind": "Field", "Component": "Script", "Field": "ExecutionOrder", "Value": 2 },
				                    { "PrefabEntityID": "66425a047af78946", "Kind": "AddComponent", "Component": "Script", "Field": "",
				                      "Value": { "Script": "22d04163305d2e9f", "Fields": {}, "ExecutionOrder": 0 } },
				                    { "PrefabEntityID": "55425a047af78945", "Kind": "EntityKey", "Component": "", "Field": "Name", "Value": "Brick" } ] },
				                  "PrefabLink": { "PrefabEntityID": "55425a047af78945", "InstanceRoot": "5e00000000000001" },
				                  "Script": { "Script": "33d04163305d2e9f", "Fields": { "Points": 3 }, "ExecutionOrder": 2 } } },
				              { "ID": "5e00000000000002", "Name": "Plain", "Parent": null, "Active": true, "Tags": [],
				                "Components": { "Script": { "Script": "44d04163305d2e9f" } } } ] })");
			LoadReport report;
			const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
			REQUIRE_MESSAGE(upgraded.has_value(), (upgraded ? std::string() : upgraded.error().ToString()));
			CHECK(report.Migrated);
			CHECK(document["ComponentVersions"]["Script"] == 2);
			const Json& components = document["Entities"][0]["Components"];
			CHECK(components["Script"] == ParseJson(R"({ "Scripts": [ { "Script": "33d04163305d2e9f", "Fields": { "Points": 3 }, "ExecutionOrder": 2 } ] })"));
			// A version 1 component without its optional members keeps them absent inside its slot.
			CHECK(document["Entities"][1]["Components"]["Script"] == ParseJson(R"({ "Scripts": [ { "Script": "44d04163305d2e9f" } ] })"));
			const Json& overrides = components["Prefab"]["Overrides"];
			REQUIRE(overrides.size() == 4);
			CHECK(overrides[0]["Field"] == Json("Scripts/0/Fields"));
			CHECK(overrides[0]["Value"] == ParseJson(R"({ "Points": 3 })"));
			CHECK(overrides[1]["Field"] == Json("Scripts/0/ExecutionOrder"));
			CHECK(overrides[2]["Value"] == ParseJson(R"({ "Scripts": [ { "Script": "22d04163305d2e9f", "Fields": {}, "ExecutionOrder": 0 } ] })"));
			CHECK(overrides[3]["Field"] == Json("Name"));
		}

		TEST_CASE("Migrations: a failing component migration is located in the document and changes nothing")
		{
			const Scope<TypeRegistry> registry = CreateVersionedRegistry();
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 1, "Name": "V", "Seed": 0, "ComponentVersions": { "Versioned": 1 },
				"Entities": [ { "ID": "5e00000000000001", "Components": { "Versioned": { "Old": 5 } } },
				              { "ID": "5e00000000000002", "Components": { "Versioned": { "Wrong": 1 } } } ] })");
			const Json original = document;
			LoadReport report;
			const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
			REQUIRE_FALSE(upgraded.has_value());
			CHECK(upgraded.error().GetCode() == ErrorCode::Validation);
			CHECK(upgraded.error().GetLocation().JsonPointer == std::string("/Entities/1/Components/Versioned"));
			CHECK(document == original);
			CHECK_FALSE(report.Migrated);
		}

		TEST_CASE("Migrations: component version entries are positive integers")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			for (const std::string_view entry : { "0", "-1", "1.5", "\"1\"" })
			{
				INFO(std::string(entry));
				Json document =
					ParseJson(std::format(R"({{ "Format": "Scene", "Version": 1, "ComponentVersions": {{ "Transform": {} }}, "Entities": [] }})", entry));
				const Json original = document;
				LoadReport report;
				const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
				REQUIRE_FALSE(upgraded.has_value());
				CHECK(upgraded.error().GetCode() == ErrorCode::Validation);
				CHECK(upgraded.error().GetLocation().JsonPointer == std::string("/ComponentVersions/Transform"));
				CHECK(document == original);
			}
		}

		TEST_CASE("Migrations: a missing or non-integer Version is a located Validation error")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const std::array<std::pair<std::string_view, std::string_view>, 3> cases = { {
				{ R"({ "Format": "Scene", "Entities": [] })", "" },
				{ R"({ "Format": "Scene", "Version": "1", "Entities": [] })", "/Version" },
				{ R"({ "Format": "Scene", "Version": -1, "Entities": [] })", "/Version" },
			} };
			for (const auto& [text, pointer] : cases)
			{
				INFO(std::string(text));
				Json document = ParseJson(text);
				LoadReport report;
				const Status upgraded = Migrations::UpgradeDocument(document, DocumentKind::Scene, *registry, report);
				REQUIRE_FALSE(upgraded.has_value());
				CHECK(upgraded.error().GetCode() == ErrorCode::Validation);
				CHECK(upgraded.error().GetLocation().JsonPointer == std::string(pointer));
			}
		}

		TEST_CASE("Migrations: version 0 documents that do not have the version 0 shape are located errors")
		{
			const std::array<std::pair<std::string_view, std::string_view>, 6> cases = { {
				{ R"({ "Version": 0, "ComponentVersions": {}, "Entities": [] })", "/ComponentVersions" },
				{ R"({ "Version": 0, "Entities": {} })", "/Entities" },
				{ R"({ "Version": 0, "Entities": [ { "ID": "5e00000000000001", "Active": true } ] })", "/Entities/0/Active" },
				{ R"({ "Version": 0, "Entities": [ { "ID": "5e00000000000001", "Components": {} } ] })", "/Entities/0/Components" },
				{ R"({ "Version": 0, "Entities": [ { "ID": "5e00000000000001", "Components": [ { "X": 1 } ] } ] })", "/Entities/0/Components/0" },
				{ R"({ "Version": 0, "Entities": [ { "ID": "5e00000000000001", "Components": [ { "Type": 3 } ] } ] })", "/Entities/0/Components/0/Type" },
			} };
			for (const auto& [text, pointer] : cases)
			{
				INFO(std::string(text));
				Json document = ParseJson(text);
				const Json original = document;
				const Status upgraded = Migrations::UpgradeVersion0To1(document);
				REQUIRE_FALSE(upgraded.has_value());
				CHECK(upgraded.error().GetCode() == ErrorCode::Validation);
				CHECK(upgraded.error().GetLocation().JsonPointer == std::string(pointer));
				CHECK(document == original);
			}
		}

		TEST_CASE("Migrations: the version 0 step keeps the member order and puts ComponentVersions before Entities")
		{
			Json document = ParseJson(R"({ "Format": "Scene", "Version": 0, "Name": "Legacy", "Seed": 3,
				"Entities": [ { "ID": "5e00000000000001", "Name": "A", "Parent": null, "Enabled": true, "Tags": [],
				                "Components": [ { "Type": "SphereCollider", "Radius": 1 }, { "Type": "Transform" } ] } ] })");
			REQUIRE(Migrations::UpgradeVersion0To1(document).has_value());
			CHECK(KeysOf(document) == std::vector<std::string>{ "Format", "Version", "Name", "Seed", "ComponentVersions", "Entities" });
			CHECK(KeysOf(document["ComponentVersions"]) == std::vector<std::string>{ "SphereCollider", "Transform" });
			const Json& entity = document["Entities"][0];
			CHECK(KeysOf(entity) == std::vector<std::string>{ "ID", "Name", "Parent", "Active", "Tags", "Components" });
			CHECK(KeysOf(entity["Components"]) == std::vector<std::string>{ "SphereCollider", "Transform" });
			CHECK(entity["Components"]["Transform"] == Json::object());

			Json empty = ParseJson(R"({ "Format": "Prefab", "Version": 0, "Name": "Empty", "Root": "5e00000000000001" })");
			REQUIRE(Migrations::UpgradeVersion0To1(empty).has_value());
			CHECK(KeysOf(empty) == std::vector<std::string>{ "Format", "Version", "Name", "Root", "ComponentVersions" });
			CHECK(empty["Version"] == 1);
		}
	}

}
