#include "TestsPCH.h"

#include "EditorCore/Automation/RegisterMethods.h"

#include "Engine/AssetPipeline/ImporterRegistry.h"
#include "Engine/Automation/Methods/RegisterSharedMethods.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Core/EventLog.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Reflection/EnumInfo.h"
#include "Engine/Reflection/JsonSchema.h"
#include "Engine/Reflection/RandomValueGenerator.h"
#include "Engine/Reflection/StructInfo.h"
#include "Support/AutomationTestClient.h"

#include <set>

namespace Engine {

	// The M4 method set (Roadmap M4), M5's screenshot methods (registered at the M4/M5 merge, ADR 0009 decision 33), M6's
	// asset.*, prefab.*, entity.bounds and project.refreshAssets (ADR 0010 decision 20), M7's play.*, input.inject and
	// project.export (ADR 0012 decisions 4, 8 and 14), M11's physics.bodyInfo (ADR 0014 decision 18), M12's audio.stats
	// (ADR 0015 decision 15), M19's input.readReplay and native.* (ADR 0030 decisions 14 and 32), M18's shaders.reload and
	// profiler.capture (ADR 0029 decisions 3 and 11), M20's scene.list, scene.activate and scene.close
	// (Docs/Decisions/0031-m20-contract.md decision 14), M21's physics2d.raycast, physics2d.overlap and physics2d.bodyInfo
	// (Docs/Decisions/0032-m21-contract.md decisions 15 and 27) and tilemap.paint (decision 26), M22's ui.tree
	// (Docs/Decisions/0033-m22-contract.md decision 8) and ui.createWidget (decision 32), M23's animation.preview
	// (Docs/Decisions/0034-m23-contract.md decision 32), M24's ten graph edit and read methods (Docs/Decisions/0035-m24-contract.md
	// decision 12) and graph.liveValues (decision 14), M26's lighting.bake, terrain.edit and terrain.importHeightmap
	// (Docs/Decisions/0037-m26-contract.md decisions 8, 20 and 23), M35's play.setWorldPaused
	// (Docs/Decisions/0050-m35-pause-entity-state.md decision 5), M28's savedata.get, savedata.set and savedata.clear
	// (Docs/Decisions/0043-m28-game-services.md decision 8), M30's navigation.bake (Docs/Decisions/0045-m30-navigation.md
	// decision 8), M37's physics.jointInfo (Docs/Decisions/0054-m37-joints.md decision 10), M44's physics.vehicleInfo
	// (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3), M47's water.sample (Docs/Decisions/0065-m47-water.md
	// decision 3) and M70's physics.ropeInfo (Docs/Decisions/0094-m70-ropes.md decision 3I), test hooks excluded.
	static const std::vector<std::string>& GetExpectedMethodNames()
	{
		static const std::vector<std::string> ExpectedNames = { "animation.preview", "asset.create", "asset.delete", "asset.getImportSettings", "asset.getProperties",
			"asset.import", "asset.info", "asset.list", "asset.move", "asset.reimport", "asset.setImportSettings", "asset.setProperties",
			"audio.stats", "component.list", "component.schema", "docs.get", "edit.batch", "edit.getSelection", "edit.history", "edit.redo", "edit.select",
			"edit.undo", "editor.screenshot", "editor.state", "entity.bounds", "entity.create", "entity.destroy", "entity.duplicate", "entity.get",
			"entity.reparent", "entity.update", "events.read", "foliage.edit", "graph.addNode", "graph.connect", "graph.create", "graph.disconnect",
			"graph.liveValues", "graph.moveNodes", "graph.nodes", "graph.read", "graph.removeNodes", "graph.setMembers", "graph.setValues", "input.inject", "input.readReplay",
			"input.record", "input.replay", "lighting.bake", "log.read",
			"native.build", "native.getComponents", "native.load", "native.read", "native.setComponents", "native.status", "native.write",
			"navigation.bake", "physics.bodyInfo", "physics.jointInfo", "physics.ropeInfo", "physics.vehicleInfo", "physics2d.bodyInfo", "physics2d.overlap", "physics2d.raycast", "play.pause", "play.resume",
			"play.setTimeScale", "play.setWorldPaused", "play.start", "play.state", "play.step", "play.stop", "play.waitFor", "prefab.apply", "prefab.create", "prefab.instantiate", "prefab.revert",
			"prefab.unpack", "profiler.capture", "project.create", "project.export", "project.getSettings", "project.info", "project.open", "project.refreshAssets",
			"project.save", "project.setSettings", "project.upgrade", "project.validate", "rpc.discover", "savedata.clear", "savedata.get", "savedata.set",
			"scene.activate", "scene.close", "scene.diff", "scene.get",
			"scene.list", "scene.new", "scene.open", "scene.query", "scene.raycast", "scene.save", "scene.tree", "script.check", "script.create", "script.errors", "script.eval", "script.fields", "script.read", "script.write",
			"session.hello", "session.info", "session.shutdown", "shaders.reload", "stats.get", "terrain.edit", "terrain.importHeightmap", "test.list", "test.run",
			"tilemap.paint", "ui.createWidget", "ui.tree", "viewport.camera", "viewport.frame", "viewport.pick", "viewport.screenshot", "viewport.setOptions",
			"water.sample" };
		return ExpectedNames;
	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("RegisterMethods: the editor registers exactly the documented method set")
		{
			Test::EditorTestFixture fixture("RegisterSet");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			std::vector<std::string> names;
			for (const MethodDescriptor* method : methods.GetMethods())
				names.push_back(method->Specification.Name);
			CHECK(names == GetExpectedMethodNames());
		}

		TEST_CASE("RegisterMethods: the play and input methods carry their documented flags, and the Runtime gets them without start and stop")
		{
			Test::EditorTestFixture fixture("RegisterPlay");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			for (const std::string_view name : { "play.start", "play.stop", "play.pause", "play.resume", "play.step", "play.state", "play.setTimeScale",
					 "play.setWorldPaused", "input.inject" })
			{
				INFO(std::string(name));
				const MethodDescriptor* method = methods.Find(name);
				REQUIRE(method != nullptr);
				const MethodSpecification& specification = method->Specification;
				CHECK_FALSE(specification.Mutates);
				CHECK_FALSE(specification.SupportsDryRun);
				CHECK_FALSE(specification.AllowedInBatch);
				CHECK_FALSE(specification.AvailableInLauncher);
				CHECK(specification.AvailableInRuntime == (name != "play.start" && name != "play.stop"));
				CHECK(method->Pending == (name == "play.step"));
			}
			CHECK(methods.Find("play.step")->Specification.TimeoutSeconds == 600);

			// The Runtime's subset (§13.5): every shared play and input method except play.start and play.stop.
			MethodRegistry runtime(fixture.GetEngine().GetTypeRegistry());
			RegisterSharedMethods(runtime, AutomationHost::Runtime);
			runtime.Freeze();
			CHECK(runtime.Find("play.step") != nullptr);
			CHECK(runtime.Find("input.inject") != nullptr);
			CHECK(runtime.Find("play.start") == nullptr);
			CHECK(runtime.Find("play.stop") == nullptr);
		}

		TEST_CASE("RegisterMethods: test hooks are registered only when enabled")
		{
			Test::EditorTestFixture fixture("RegisterHooks");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, EditorMethodOptions{ .TestHooks = true });
			methods.Freeze();
			const MethodDescriptor* stall = methods.Find("debug.stall");
			REQUIRE(stall != nullptr);
			CHECK(stall->Specification.TestHook);
			CHECK_FALSE(stall->Specification.ExposeAsTool);
			const MethodDescriptor* pend = methods.Find("debug.pend");
			REQUIRE(pend != nullptr);
			CHECK(pend->Pending);
			CHECK_FALSE(pend->Specification.AllowedInBatch);
			CHECK_FALSE(methods.BuildToolCatalog().dump().contains("debug."));
			CHECK_FALSE(methods.BuildMethodCatalog().dump().contains("debug."));
		}

		TEST_CASE("RegisterMethods: every method has a description, structs, an example and the documented flags")
		{
			Test::EditorTestFixture fixture("RegisterMetadata");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			const std::vector<std::string> launcher = { "docs.get", "project.create", "project.open", "rpc.discover", "session.hello",
				"session.info", "session.shutdown" };
			const std::vector<std::string> tools = { "animation.preview", "asset.create", "asset.delete", "asset.getProperties", "asset.import", "asset.list", "asset.move",
				"asset.setProperties", "component.list", "component.schema", "docs.get", "edit.batch", "edit.redo", "edit.undo", "editor.screenshot",
				"entity.bounds", "entity.create", "entity.destroy", "entity.duplicate", "entity.get", "entity.reparent", "entity.update", "foliage.edit",
				"graph.addNode",
				"graph.connect", "graph.create", "graph.disconnect", "graph.liveValues", "graph.nodes", "graph.read", "graph.removeNodes", "graph.setMembers",
				"graph.setValues", "input.inject", "input.readReplay", "input.record", "input.replay", "lighting.bake", "log.read", "native.build",
				"native.getComponents", "native.load", "native.read",
				"native.setComponents", "native.status", "native.write", "navigation.bake", "play.start", "play.step", "play.stop", "play.waitFor", "prefab.apply", "prefab.create", "prefab.instantiate", "project.create",
				"project.export", "project.getSettings", "project.open", "project.save", "project.setSettings", "project.upgrade", "project.validate",
				"savedata.clear", "savedata.get", "savedata.set", "scene.activate", "scene.close", "scene.diff", "scene.list", "scene.new", "scene.open",
				"scene.query", "scene.save", "scene.tree", "script.check", "script.create", "script.errors", "script.eval", "script.read", "script.write",
				"terrain.edit", "terrain.importHeightmap",
				"test.run", "tilemap.paint", "ui.createWidget", "ui.tree", "viewport.screenshot" };
			// The edit.batch ops (ADR 0008 decision 8): pure reads and methods whose effects all go through Execute. asset.import and
			// asset.reimport are pending operations; project.refreshAssets writes outside a command (ADR 0010 decision 20).
			const std::vector<std::string> batchable = { "asset.create", "asset.delete", "asset.getImportSettings", "asset.getProperties",
				"asset.info", "asset.list", "asset.move", "asset.setImportSettings", "asset.setProperties", "audio.stats", "component.list", "component.schema",
				"docs.get", "edit.getSelection", "edit.history", "editor.state", "entity.bounds", "entity.create", "entity.destroy", "entity.duplicate", "entity.get",
				"entity.reparent", "entity.update", "events.read", "graph.addNode", "graph.connect", "graph.create", "graph.disconnect", "graph.liveValues",
				"graph.moveNodes", "graph.nodes", "graph.read", "graph.removeNodes", "graph.setMembers", "graph.setValues", "log.read", "native.getComponents", "native.read",
				"native.setComponents", "native.status",
				"native.write", "physics.bodyInfo", "physics.jointInfo", "physics.ropeInfo", "physics.vehicleInfo", "physics2d.bodyInfo", "physics2d.overlap", "physics2d.raycast", "prefab.apply", "prefab.create", "prefab.instantiate",
				"prefab.revert", "prefab.unpack", "project.getSettings", "project.info", "project.setSettings", "project.validate", "rpc.discover", "scene.diff",
				"scene.get", "scene.query", "scene.raycast", "scene.tree", "script.check", "script.create", "script.errors", "script.fields", "script.read", "script.write",
				"session.info", "stats.get", "tilemap.paint", "ui.createWidget", "ui.tree", "viewport.pick", "water.sample" };
			for (const MethodDescriptor* method : methods.GetMethods())
			{
				const MethodSpecification& specification = method->Specification;
				INFO(specification.Name);
				CHECK_FALSE(specification.Description.empty());
				CHECK(method->Params != nullptr);
				CHECK(method->Result != nullptr);
				CHECK_FALSE(specification.Examples.empty());
				const bool inLauncher = std::find(launcher.begin(), launcher.end(), specification.Name) != launcher.end();
				CHECK(specification.AvailableInLauncher == inLauncher);
				const bool isTool = std::find(tools.begin(), tools.end(), specification.Name) != tools.end();
				CHECK(specification.ExposeAsTool == isTool);
				const bool isBatchable = std::find(batchable.begin(), batchable.end(), specification.Name) != batchable.end();
				CHECK(specification.AllowedInBatch == isBatchable);
				if (specification.SupportsDryRun)
					CHECK((specification.Mutates || specification.Name == "project.validate" || specification.Name == "scene.raycast"
						|| specification.Name == "stats.get" || specification.Name == "viewport.pick"));
			}
		}

		TEST_CASE("RegisterMethods: every automation struct passes the registry round trips and its schema")
		{
			// §5.4's registry suite for the automation structs: default and seeded random values serialize, read back equal and
			// validate against their schema.
			Test::EditorTestFixture fixture("RegisterStructs");
			const TypeRegistry& types = fixture.GetEngine().GetTypeRegistry();
			MethodRegistry methods(types);
			RegisterEditorMethods(methods, EditorMethodOptions{ .TestHooks = true });
			methods.Freeze();
			RandomValueGenerator generator(types, 0x4D34);
			for (const MethodDescriptor* method : methods.GetMethods())
			{
				for (const StructInfo* type : { method->Params, method->Result })
				{
					REQUIRE(type != nullptr);
					INFO(method->Specification.Name << " " << type->GetName());
					const Json schema = JsonSchema::ForStruct(*type);
					CHECK(JsonSchema::Validate(schema, type->MakeDefaultJson()).has_value());
					for (int iteration = 0; iteration < 20; ++iteration)
					{
						ObjectPtr object = type->CreateDefault();
						generator.Randomize(*type, object.get());
						const Result<Json> json = type->ToJson(object.get());
						REQUIRE(json.has_value());
						CHECK(JsonSchema::Validate(schema, *json).has_value());
					}
				}
			}
		}

		TEST_CASE("RegisterMethods: every type RegisterEditorMethodTypes adds is described and round-trips through its schema")
		{
			// The editor's automation types follow the engine's in registration order, starting with EntitySummary
			// (RegisterAutomationCommonTypes runs first). §5.4's registry suite for them: descriptions everywhere, and default and
			// seeded random values serialize, read back equal and validate against their schema.
			Test::EditorTestFixture fixture("RegisterTypes");
			const TypeRegistry& types = fixture.GetEngine().GetTypeRegistry();
			const std::span<const StructInfo* const> structs = types.GetStructs();
			const auto first = std::find_if(structs.begin(), structs.end(), [](const StructInfo* type)
			{
				return type->GetName() == "EntitySummary";
			});
			REQUIRE(first != structs.end());
			const std::vector<const StructInfo*> automation(first, structs.end());
			// The importers' settings structs (RegisterAssetPipelineTypes) are engine data, which keeps its PascalCase keys
			// (convention 2 of MethodRegistry.h); every other automation struct has camelCase keys.
			TypeRegistry pipeline;
			RegisterAssetPipelineTypes(pipeline);
			std::set<std::string> engineData;
			for (const StructInfo* type : pipeline.GetStructs())
				engineData.insert(type->GetName());
			for (const std::string_view name : { "NoParams", "AssetSummary", "ProjectDiagnostic", "SessionHelloParams", "EntityCreateParams",
					 "EntityBoundsResult", "EditBatchOp", "LogReadMethodResult", "ViewportScreenshotParams", "EditorScreenshotResult",
					 "AssetInfoResult", "PrefabOverrideKey", "ProjectRefreshAssetsResult", "DebugPendResult" })
			{
				INFO(std::string(name));
				CHECK(std::ranges::any_of(automation, [name](const StructInfo* type)
				{
					return type->GetName() == name;
				}));
			}

			RandomValueGenerator generator(types, 0x4D35);
			for (const StructInfo* type : automation)
			{
				INFO(type->GetName());
				CHECK_FALSE(type->GetDescription().empty());
				for (const Scope<FieldInfo>& field : type->GetFields())
				{
					INFO(field->GetName());
					CHECK_FALSE(field->GetDescription().empty());
					// JSON keys are camelCase (ADR 0008 decision 8).
					if (!engineData.contains(type->GetName()))
						CHECK(std::islower(static_cast<unsigned char>(field->GetName().front())) != 0);
				}
				const Json schema = JsonSchema::ForStruct(*type);
				const Json defaults = type->MakeDefaultJson();
				CHECK(JsonSchema::Validate(schema, defaults).has_value());
				for (int iteration = 0; iteration < 20; ++iteration)
				{
					ObjectPtr object = type->CreateDefault();
					generator.Randomize(*type, object.get());
					const Result<Json> json = type->ToJson(object.get());
					REQUIRE(json.has_value());
					CHECK(JsonSchema::Validate(schema, *json).has_value());
					ObjectPtr read = type->CreateDefault();
					REQUIRE(type->FromJson(read.get(), JsonReader(*json), ReadContext{}).has_value());
					const Result<Json> again = type->ToJson(read.get());
					REQUIRE(again.has_value());
					CHECK(*again == *json);
				}
			}
		}

		TEST_CASE("RegisterMethods: the automation enums are registered with canonical names")
		{
			Test::EditorTestFixture fixture("RegisterEnums");
			const TypeRegistry& types = fixture.GetEngine().GetTypeRegistry();
			for (const std::string_view name : { "SceneTarget", "CommandOrigin", "DiagnosticSeverity", "LogLevel", "LogChannel", "EngineEventType",
					 "ValidationScope", "ProjectTemplate", "SceneTemplate", "SceneTreeFormat", "SceneDiffAgainst", "SceneEntityChangeKind", "ViewportView",
					 "AssetType", "AssetState", "AssetCreateType", "PlayMode", "PlayRunState", "PlayStepRender", "InputEventType", "InputEventState" })
			{
				INFO(std::string(name));
				const EnumInfo* info = types.FindEnum(name);
				REQUIRE(info != nullptr);
				CHECK_FALSE(info->GetEntries().empty());
			}
			const EnumInfo* format = types.FindEnum("SceneTreeFormat");
			REQUIRE(format != nullptr);
			REQUIRE(format->FindByNameIgnoreCase("JSON") != nullptr);
			CHECK(format->FindByNameIgnoreCase("JSON")->Name == "Json");
			const EnumInfo* events = types.FindEnum("EngineEventType");
			REQUIRE(events != nullptr);
			// M18 appends GpuDeviceLost, then M20 SceneActivated and SceneClosed (Docs/Decisions/0031-m20-contract.md decision 22).
			CHECK(events->GetEntries().size() == 14);
			// M18 (Docs/Decisions/0029-m18-contract.md decision 31): appended, so events.read {types} takes it by name.
			const EnumEntry* deviceLost = events->FindByNameIgnoreCase("gpudevicelost");
			REQUIRE(deviceLost != nullptr);
			CHECK(deviceLost->Name == "GpuDeviceLost");
			CHECK(deviceLost->Value == static_cast<int64_t>(EngineEventType::GpuDeviceLost));
		}

		TEST_CASE("RegisterMethods: the tool catalogue's input schemas are compact")
		{
			Test::EditorTestFixture fixture("RegisterCatalog");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			Json catalog = methods.BuildToolCatalog();
			// The 25 M4 tools, viewport_screenshot and editor_screenshot, and M6's asset_list, asset_import, asset_create,
			// asset_set_properties, asset_move, asset_delete, prefab_create, prefab_instantiate, prefab_apply and entity_bounds, and
			// M7's play_start, play_stop, play_step, input_inject and project_export, plus M13's ten script/replay/test tools, and
			// M16's project_upgrade (friction S3-09), M17's asset_get_properties (friction F11), M19's input_read_replay
			// (ADR 0030 decision 14) and seven native tools (decision 32), M20's scene_list, scene_activate and scene_close
			// (Docs/Decisions/0031-m20-contract.md decision 14), M21's tilemap_paint (Docs/Decisions/0032-m21-contract.md
			// decision 26), M22's ui_tree (Docs/Decisions/0033-m22-contract.md decision 8) and ui_create_widget (decision 32), M23's
			// animation_preview (Docs/Decisions/0034-m23-contract.md decision 32), M24's ten graph tools: the nine graph edit and read
			// tools, every one but graph.moveNodes (Docs/Decisions/0035-m24-contract.md decision 12), and graph_live_values (decision
			// 14), M26's lighting_bake, terrain_edit and terrain_import_heightmap (Docs/Decisions/0037-m26-contract.md decisions 8,
			// 20 and 23), M28's savedata_get, savedata_set and savedata_clear (Docs/Decisions/0043-m28-game-services.md decision
			// 8), M30's navigation_bake (Docs/Decisions/0045-m30-navigation.md decision 8) and M49's foliage_edit
			// (Docs/Decisions/0068-m49-scatter.md decision 3C).
			CHECK(catalog["Tools"].size() == 87);
			for (Json& tool : catalog["Tools"])
			{
				INFO(tool["name"].dump());
				CHECK_FALSE(tool["inputSchema"].contains("$defs"));
				CHECK(tool["inputSchema"].dump().size() < 4096);
			}
		}

		TEST_CASE("RegisterMethods: audio.stats is a read-only shared method of the Runtime subset, not a tool")
		{
			// M12 (Docs/Decisions/0015-m12-decisions.md decision 15; Architecture §13.5, §13.8).
			Test::EditorTestFixture fixture("RegisterAudio");
			const TypeRegistry& types = fixture.GetEngine().GetTypeRegistry();
			MethodRegistry methods(types);
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			const MethodDescriptor* stats = methods.Find("audio.stats");
			REQUIRE(stats != nullptr);
			const MethodSpecification& specification = stats->Specification;
			CHECK_FALSE(specification.Mutates);
			CHECK_FALSE(specification.SupportsDryRun);
			CHECK_FALSE(specification.ExposeAsTool);
			CHECK_FALSE(specification.AvailableInLauncher);
			CHECK(specification.AllowedInBatch);
			CHECK(specification.AvailableInRuntime);
			CHECK_FALSE(stats->Pending);
			REQUIRE(stats->Params != nullptr);
			CHECK(stats->Params->GetName() == "NoParams");
			REQUIRE(stats->Result != nullptr);
			CHECK(stats->Result->GetName() == "AudioStatsResult");
			for (const std::string_view name : { "AudioDeviceState", "AudioTimeSource", "AudioGroup" })
			{
				INFO(std::string(name));
				const EnumInfo* info = types.FindEnum(name);
				REQUIRE(info != nullptr);
				CHECK_FALSE(info->GetEntries().empty());
			}

			MethodRegistry runtime(types);
			RegisterSharedMethods(runtime, AutomationHost::Runtime);
			runtime.Freeze();
			CHECK(runtime.Find("audio.stats") != nullptr);
		}
	}

}
