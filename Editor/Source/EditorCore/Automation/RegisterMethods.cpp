#include "EditorPCH.h"
#include "EditorCore/Automation/RegisterMethods.h"

#include "EditorCore/Automation/AnimationMethods.h"
#include "EditorCore/Automation/AssetMethods.h"
#include "EditorCore/Automation/AutomationTypes.h"
#include "EditorCore/Automation/ComponentMethods.h"
#include "EditorCore/Automation/DebugMethods.h"
#include "EditorCore/Automation/EditMethods.h"
#include "EditorCore/Automation/EditorMethods.h"
#include "EditorCore/Automation/EntityMethods.h"
#include "EditorCore/Automation/ExportMethods.h"
#include "EditorCore/Automation/FoliageMethods.h"
#include "EditorCore/Automation/GraphMethods.h"
#include "EditorCore/Automation/LightingMethods.h"
#include "EditorCore/Automation/NativeMethods.h"
#include "EditorCore/Automation/NavigationMethods.h"
#include "EditorCore/Automation/ObserveMethods.h"
#include "EditorCore/Automation/PrefabMethods.h"
#include "EditorCore/Automation/ProfilerMethods.h"
#include "EditorCore/Automation/ProjectMethods.h"
#include "EditorCore/Automation/SaveDataMethods.h"
#include "EditorCore/Automation/SceneMethods.h"
#include "EditorCore/Automation/ScreenshotMethods.h"
#include "EditorCore/Automation/ScriptMethods.h"
#include "EditorCore/Automation/ShaderMethods.h"
#include "EditorCore/Automation/TerrainMethods.h"
#include "EditorCore/Automation/TestMethods.h"
#include "EditorCore/Automation/TilemapMethods.h"
#include "EditorCore/Automation/UiAuthoringMethods.h"
#include "EditorCore/Automation/ViewportMethods.h"
#include "EditorCore/Automation/ViewportPickMethods.h"
#include "EditorCore/Project/ProjectValidator.h"
#include "Engine/AssetPipeline/ImporterRegistry.h"
#include "Engine/Automation/Methods/RegisterSharedMethods.h"

namespace Engine {

	void RegisterEditorMethodTypes(TypeRegistry& registry)
	{
		// Shared types first: the domains' structs use them as field types (TypeRegistry asserts registration before use).
		RegisterAutomationCommonTypes(registry);
		// The domains the Runtime shares (Engine/Automation/Methods; M7): input, play, viewport.screenshot, and the session,
		// rpc, scene, entity and observe reads moved from EditorCore, whose types (SceneSummary, EntityDetails) the editor's
		// own scene and entity results use.
		RegisterSharedMethodTypes(registry);
		// The importers' settings structs (§5.4): asset.getImportSettings and asset.setImportSettings validate against them.
		RegisterAssetPipelineTypes(registry);
		RegisterProjectValidatorTypes(registry);
		RegisterProjectMethodTypes(registry);
		RegisterEditorSceneMethodTypes(registry);
		RegisterEditorEntityMethodTypes(registry);
		RegisterComponentMethodTypes(registry);
		RegisterEditMethodTypes(registry);
		RegisterEditorStateMethodTypes(registry);
		RegisterViewportMethodTypes(registry);
		RegisterViewportPickMethodTypes(registry);
		RegisterEditorObserveMethodTypes(registry);
		RegisterScreenshotMethodTypes(registry);
		RegisterAssetMethodTypes(registry);
		RegisterPrefabMethodTypes(registry);
		RegisterExportMethodTypes(registry);
		RegisterDebugMethodTypes(registry);
		RegisterEditorScriptMethodTypes(registry);
		RegisterTestMethodTypes(registry);
		// M19 (Docs/Decisions/0030-m19-contract.md decision 32): the native module's methods.
		RegisterNativeMethodTypes(registry);
		// M18 (ADR 0029 decisions 3 and 11): the editor's shader hot reload and its Chrome trace capture.
		RegisterShaderMethodTypes(registry);
		RegisterProfilerMethodTypes(registry);
		// M21 (Docs/Decisions/0032-m21-contract.md decision 26): tilemap.paint.
		RegisterTilemapMethodTypes(registry);
		// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 32): ui.createWidget; phase 2 appends in landing order.
		RegisterUiAuthoringMethodTypes(registry);
		// M23 (Docs/Decisions/0034-m23-contract.md decision 32): the editor's animation preview.
		RegisterAnimationMethodTypes(registry);
		// M24 (Docs/Decisions/0035-m24-contract.md decision 22): the graph edit methods; phase 3 appends in landing order.
		RegisterGraphMethodTypes(registry);
		// M26 (Docs/Decisions/0037-m26-contract.md decision 8): lighting.bake; phase 3 appends in landing order (M24's first).
		RegisterLightingMethodTypes(registry);
		// M26 (Docs/Decisions/0037-m26-contract.md decisions 20 and 23): terrain.importHeightmap and terrain.edit.
		RegisterTerrainMethodTypes(registry);
		RegisterSaveDataMethodTypes(registry); // M28, Docs/Decisions/0043-m28-game-services.md decision 8
		// M30 (Docs/Decisions/0045-m30-navigation.md decision 8): navigation.bake; phase 5 appends in landing order (after M28's).
		RegisterNavigationMethodTypes(registry);
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3C): foliage.edit; phase 9 appends in train order.
		RegisterFoliageMethodTypes(registry);
	}

	void RegisterEditorMethods(MethodRegistry& methods, const EditorMethodOptions& options)
	{
		RegisterProjectMethods(methods);
		RegisterEditorSceneMethods(methods);
		RegisterEditorEntityMethods(methods);
		RegisterComponentMethods(methods);
		RegisterEditMethods(methods);
		RegisterEditorStateMethods(methods);
		RegisterViewportMethods(methods);
		RegisterViewportPickMethods(methods);
		RegisterEditorObserveMethods(methods);
		RegisterScreenshotMethods(methods);
		RegisterAssetMethods(methods);
		RegisterPrefabMethods(methods);
		RegisterExportMethods(methods);
		RegisterSharedMethods(methods, AutomationHost::Editor);
		RegisterEditorScriptMethods(methods);
		RegisterTestMethods(methods);
		RegisterNativeMethods(methods);
		RegisterShaderMethods(methods);
		RegisterProfilerMethods(methods);
		RegisterTilemapMethods(methods);
		RegisterUiAuthoringMethods(methods); // M22 C22.2, Docs/Decisions/0033-m22-contract.md decision 32
		RegisterAnimationMethods(methods);
		RegisterGraphMethods(methods);          // M24 W24.1, Docs/Decisions/0035-m24-contract.md decision 12
		RegisterGraphLiveValueMethods(methods); // M24 W24.2, decision 14
		RegisterLightingMethods(methods);       // M26, Docs/Decisions/0037-m26-contract.md decision 8
		RegisterTerrainMethods(methods);        // M26, Docs/Decisions/0037-m26-contract.md decisions 20 and 23
		RegisterSaveDataMethods(methods);       // M28, Docs/Decisions/0043-m28-game-services.md decision 8
		RegisterNavigationMethods(methods);     // M30, Docs/Decisions/0045-m30-navigation.md decision 8
		RegisterFoliageMethods(methods);        // M49, Docs/Decisions/0068-m49-scatter.md decision 3C
		if (options.TestHooks)
			RegisterDebugMethods(methods);
	}

}
