#include "EditorPCH.h"
#include "EditorCore/Project/ProjectValidator.h"

#include "EditorCore/Commands/AssetEditCommand.h"
#include "EditorCore/Commands/AssetMoveCommand.h"
#include "EditorCore/Commands/ProjectSettingsCommand.h"
#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Private/OpenScenes.h"
#include "EditorCore/Scripting/EditorScriptService.h"
#include "EditorCore/Scripting/Private/ScriptValidation.h"
#include "Engine/App/EngineContext.h"
#include "Engine/Asset/AssetMetadata.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/ScriptData.h"
#include "Engine/Asset/SpriteSheetData.h"
#include "Engine/Asset/TilemapData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/AssetPipeline/Graph/GraphDocument.h"
#include "Engine/AssetPipeline/Graph/GraphNodeLibrary.h"
#include "Engine/AssetPipeline/Graph/GraphTranspiler.h"
#include "Engine/AssetPipeline/ImporterRegistry.h"
#include "Engine/AssetPipeline/Importers/GraphImporter.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/PathGlob.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/PointShadowMaps.h"
#include "Engine/Renderer/SpotShadowAtlas.h"
#include "Engine/Scene/AnimationValidation.h"
#include "Engine/Scene/AnimatorIk.h"
#include "Engine/Scene/AudioOcclusionValidation.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/BoneAttachments.h"
#include "Engine/Scene/CameraLensValidation.h"
#include "Engine/Scene/CameraTargetValidation.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/ComponentHostOps.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/BuoyancyComponent.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/PointLightComponent.h"
#include "Engine/Scene/Components/PrefabInstanceComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SpotLightComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Components/UiScrollViewComponent.h"
#include "Engine/Scene/Components/UiSliderComponent.h"
#include "Engine/Scene/Components/UiTextInputComponent.h"
#include "Engine/Scene/Components/UiToggleComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/DecalValidation.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/FoliageValidation.h"
#include "Engine/Scene/LoadReport.h"
#include "Engine/Scene/Migrations.h"
#include "Engine/Scene/NavigationValidation.h"
#include "Engine/Scene/ParticleWorldValidation.h"
#include "Engine/Scene/Physics2DValidation.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/PhysicsMassValidation.h"
#include "Engine/Scene/PhysicsRopes.h"
#include "Engine/Scene/PhysicsSurfaceValidation.h"
#include "Engine/Scene/PhysicsValidation.h"
#include "Engine/Scene/PhysicsVehicles.h"
#include "Engine/Scene/PlanarReflectionValidation.h"
#include "Engine/Scene/Prefab.h"
#include "Engine/Scene/ProbeValidation.h"
#include "Engine/Scene/RenderAnnotations.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SkyValidation.h"
#include "Engine/Scene/SpriteValidation.h"
#include "Engine/Scene/StaticScenery.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scene/SubSceneValidation.h"
#include "Engine/Scene/TerrainValidation.h"
#include "Engine/Scene/UiMaskValidation.h"
#include "Engine/Scene/VolumetricFogValidation.h"
#include "Engine/Scene/WaterValidation.h"
#include "Engine/Scripting/ScriptAssetLoads.h"
#include "Engine/Session/PlayInput.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <format>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

// The validator (Architecture §13.7, ADR 0008 decision 17; the asset checks of M6, ADR 0010 decision 5; the physics checks
// of M11, ADR 0014 decision 15; the audio checks of M12, ADR 0015 decision 12; the light limit of M8, ADR 0013 decision 7).
// The code list and the load-code mapping (ADR 0006 decision 35) are data the contracts froze.

namespace Engine {

	namespace {

		constexpr std::string_view ScriptCompileErrorCode = "SCRIPT_COMPILE_ERROR";
		constexpr std::string_view ScriptTypeErrorCode = "SCRIPT_TYPE_ERROR";
		constexpr std::string_view ScriptNotBehaviourCode = "SCRIPT_NOT_A_BEHAVIOUR";
		constexpr std::string_view ScriptUnknownOverrideCode = "SCRIPT_UNKNOWN_FIELD_OVERRIDE";
		constexpr std::string_view ScriptFieldMismatchCode = "SCRIPT_FIELD_TYPE_MISMATCH";
		constexpr std::string_view InputUnknownActionCode = "INPUT_UNKNOWN_ACTION";
		constexpr std::string_view TestSuiteInvalidCode = "TEST_SUITE_INVALID";
		// M22 (Docs/Decisions/0033-m22-contract.md decision 13): the UI checks of CheckUi.
		constexpr std::string_view UiElementWithoutCanvasCode = "UI_ELEMENT_WITHOUT_CANVAS";
		constexpr std::string_view UiImageFrameOutOfRangeCode = "UI_IMAGE_FRAME_OUT_OF_RANGE";
		// M22 (Docs/Decisions/0033-m22-contract.md decision 35): CheckUi's widget parts.
		constexpr std::string_view UiWidgetPartInvalidCode = "UI_WIDGET_PART_INVALID";
		// M34 (Docs/Decisions/0049-m34-characters-input.md decision 7): CheckInputActions.
		constexpr std::string_view InputInvalidActionCode = "INPUT_INVALID_ACTION";

		constexpr std::array ValidatorCodes = {
			SceneNoPrimaryCameraCode,
			SceneMultiplePrimaryCamerasCode,
			SceneDuplicateUniqueComponentCode,
			SceneNonCanonicalOrderCode,
			SceneInvalidHierarchyCode,
			SceneInconsistentPrefabLinkCode,
			EntityDuplicateIdCode,
			EntityDanglingReferenceCode,
			ComponentFieldOutOfRangeCode,
			ComponentMissingRequirementCode,
			ComponentConflictCode,
			AssetMissingCode,
			AssetTypeMismatchCode,
			AssetImportFailedCode,
			AssetOrphanMetaCode,
			AssetDuplicateHandleCode,
			AssetOrphanDependencyCode,
			AssetTangentsApproximatedCode,
			AssetUnsupportedUvSetCode,
			AssetVertexColorsIgnoredCode,
			AssetContentSkippedCode,
			PathCaseMismatchCode,
			PrefabMissingAssetCode,
			// M11 (Engine/Physics/PhysicsDiagnostics.h, ADR 0014 decision 9), in §13.7 order.
			PhysicsNonconvexDynamicCode,
			PhysicsMixedTriggerCode,
			PhysicsDynamicTriggerCode,
			PhysicsAllDofsLockedCode,
			PhysicsInvalidShapeCode,
			PhysicsAdjacentStaticBodiesCode,
			PhysicsUnknownLayerCode,
			PhysicsNonuniformScaleCode,
			PhysicsDynamicUnderMovingParentCode,
			PhysicsLimitExceededCode,
			ScriptCompileErrorCode,
			ScriptTypeErrorCode,
			ScriptNotBehaviourCode,
			ScriptUnknownOverrideCode,
			ScriptFieldMismatchCode,
			InputUnknownActionCode,
			// M12 (Scene/AudioSystem.h, FindAudioSceneIssues).
			AudioNoListenerCode,
			AudioMultiplePrimaryListenersCode,
			// M8 (Renderer/RenderPrepare.h, ADR 0013 decision 7).
			RenderNoLightingCode,
			RenderLightLimitExceededCode,
			RenderSpotShadowBudgetCode,
			BuildStartSceneMissingCode,
			BuildSceneMissingCode,
			TestSuiteInvalidCode,
			// M19 (Engine/Scripting/ScriptAssetLoads.h, Docs/Decisions/0030-m19-contract.md decision 21).
			ScriptComputedAssetLoadCode,
			// M20 (Scene/LoadReport.h, Docs/Decisions/0031-m20-contract.md decision 10), appended in landing order.
			PrefabCycleCode,
			// M21 (Scene/SpriteValidation.h and Scene/Physics2DValidation.h, Docs/Decisions/0032-m21-contract.md decision 12), in
			// that decision's order.
			SpriteUnknownSortingLayerCode,
			SpriteFrameOutOfRangeCode,
			SpriteUnknownClipCode,
			Physics2DMixedWorldsCode,
			Physics2DOffPlaneCode,
			// M21's C21.2 (Asset/TilemapData.h, Docs/Decisions/0032-m21-contract.md decision 30), after its C21.1 codes.
			TilemapFrameOutOfRangeCode,
			// M21's milestone review (Scene/SpriteValidation.h), at the end of M21's block.
			SpriteFrameOutsideTextureCode,
			// M22 (Docs/Decisions/0033-m22-contract.md decision 13), appended in landing order after M21's (ADR 0028's phase-2 ledger).
			UiElementWithoutCanvasCode,
			UiImageFrameOutOfRangeCode,
			UiWidgetPartInvalidCode,
			// M23 (Renderer/PointShadowMaps.h, Docs/Decisions/0034-m23-contract.md decision 18).
			RenderPointShadowBudgetCode,
			// M23 (Scene/AnimationValidation.h, Docs/Decisions/0034-m23-contract.md decision 30).
			AnimationNoAnimatorCode,
			AnimationSkeletonMismatchCode,
			// M24 (AssetPipeline/Graph/GraphNodeLibrary.h, Docs/Decisions/0035-m24-contract.md decision 5), appended after M23's in
			// landing order (ADR 0028's phase-3 ledger).
			GraphInvalidCode,
			GraphUnreachableNodeCode,
			// M26 (Scene/ProbeValidation.h, Docs/Decisions/0037-m26-contract.md decision 9), appended in landing order after
			// main's (ADR 0028's phase-3 ledger: after M24's at M26's merge).
			ProbeNotBakedCode,
			// M26 (Scene/TerrainValidation.h, Docs/Decisions/0037-m26-contract.md decision 9), appended in landing order after
			// M24's (ADR 0028's phase-3 ledger).
			TerrainNoHeightfieldCode,
			TerrainSplatNotRawCode,
			// M34 (Docs/Decisions/0049-m34-characters-input.md decision 7), appended in landing order after main's (ADR 0042's
			// phase 5 ledger: before M30's two).
			InputInvalidActionCode,
			// M33 (Scene/SpriteValidation.h, Docs/Decisions/0048-m33-particle-look.md decision 9), appended after the earlier
			// landers' (ADR 0042's phase-5 ledger: after M34's at M33's merge).
			ParticleFrameOutOfRangeCode,
			// M30 (Scene/NavigationValidation.h, Docs/Decisions/0045-m30-navigation.md decision 9), appended in landing order
			// after main's (ADR 0042's phase-5 ledger: after every other lander's, M34's and M33's codes among them).
			NavMeshNotBakedCode,
			NavMeshStaleCode,
			// M36 (Scene/PhysicsSurfaceValidation.h, Docs/Decisions/0053-m36-contact-surfaces.md decision 6), appended in landing
			// order after main's (ADR 0052's phase-6 ledger: M36 before M37).
			PhysicsSurfaceUnusedCode,
			// M37 (Scene/PhysicsJoints.h, Docs/Decisions/0054-m37-joints.md decision 9), appended in landing order after main's (ADR
			// 0052's phase-6 ledger: after M36's PHYSICS_SURFACE_UNUSED), an array of its own (PhysicsJointDiagnosticCodes).
			PhysicsJointInvalidCode,
			// M41 (Scene/BoneAttachments.h, Docs/Decisions/0058-m41-bone-attachments.md decision 3), appended in landing order after
			// main's (ADR 0058's phase-7 ledger: after M37's PHYSICS_JOINT_INVALID), an array of its own
			// (BoneAttachmentDiagnosticCodes).
			AnimationAttachmentInvalidCode,
			// M42 (Scene/PlanarReflectionValidation.h, Docs/Decisions/0059-m42-planar-reflections.md decision 3), appended in
			// landing order (its ledger: after M41's ANIMATION_ATTACHMENT_INVALID), an array of its own
			// (PlanarReflectionDiagnosticCodes).
			RenderReflectionInvalidCode,
			// M43 (Scene/StaticScenery.h, Docs/Decisions/0061-m43-static-scenery.md decision 3), the first of phase 8's codes in
			// train order (ADR 0060's ledger: after M42's RENDER_REFLECTION_INVALID), an array of its own
			// (StaticSceneryDiagnosticCodes).
			SceneStaticMovesCode,
			// M44 (Scene/PhysicsMassValidation.h, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3), appended in train order
			// (ADR 0060's phase-8 ledger: after M43's SCENE_STATIC_MOVES), an array of its own (PhysicsMassDiagnosticCodes).
			PhysicsMassUnusedCode,
			// M44 (Scene/PhysicsVehicles.h, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3), after its mass code, an array of
			// its own (PhysicsVehicleDiagnosticCodes).
			PhysicsVehicleInvalidCode,
			// M45 (Scene/SkyValidation.h, Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3), appended in train order (ADR
			// 0060's phase-8 ledger: after M44's codes), an array of its own (SkyDiagnosticCodes).
			SkyLightInvalidCode,
			SkyEnvironmentIgnoredCode,
			ProbeNotRelightableCode,
			// M46 (Asset/AssetDiagnostic.h, Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3I), appended in
			// train order after M45's codes (ADR 0060's phase-8 ledger), an import diagnostic beside the other ASSET_* codes.
			AssetLodInvalidCode,
			// M47 (Scene/WaterValidation.h, Docs/Decisions/0065-m47-water.md decision 3), appended in train order (phase 8's ledger:
			// after M46's ASSET_LOD_INVALID), an array of its own (WaterDiagnosticCodes).
			WaterInvalidCode,
			WaterWavesTooSteepCode,
			PhysicsBuoyancyInvalidCode,
			// M50 (Scene/SubSceneValidation.h, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3I), appended in
			// train order (phase 9's ledger: the phase's first, after M47's PHYSICS_BUOYANCY_INVALID), an array of its own
			// (SubSceneDiagnosticCodes).
			SubSceneInvalidCode,
			SubSceneNestedCode,
			SubSceneSettingsIgnoredCode,
			// M51 (Scene/NavigationValidation.h, Docs/Decisions/0070-m51-tiled-navigation.md decision 3I), appended in train order
			// (ADR 0060's phase 9 ledger: after M50's three), an array of its own (NavLinkDiagnosticCodes), checked inside
			// CheckNavigation after the mesh's codes.
			NavLinkInvalidCode,
			// M49 (Scene/FoliageValidation.h, Docs/Decisions/0068-m49-scatter.md decision 3I), appended in train order (phase 9's
			// ledger: after phase 8's PHYSICS_BUOYANCY_INVALID and the earlier phase 9 landers' codes), an array of its own
			// (FoliageDiagnosticCodes).
			FoliageInvalidCode,
			FoliageOffTerrainCode,
			// M52 (Scene/CameraTargetValidation.h, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3E),
			// appended in train order (ADR 0060's phase-9 ledger: after M47's codes and the earlier phase 9 landers'), an array of
			// its own (CameraTargetDiagnosticCodes).
			RenderCameraTargetInvalidCode,
			RenderLayerUnknownCode,
			// M57 (Scene/AnimatorIk.h, Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3H), appended in train order (ADR
			// 0060's phase 10 ledger: after M52's codes, the first of phase 10's), an array of its own (AnimatorIkDiagnosticCodes).
			AnimationIkInvalidCode,
			// M58 (Scene/UiMaskValidation.h, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3G), appended in train order
			// (ADR 0060's phase 10 ledger: after M57's ANIMATION_IK_INVALID, before M54's two), an array of its own
			// (UiMaskDiagnosticCodes).
			UiMaskInvalidCode,
			// M54 (Scene/TerrainValidation.h, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3K), appended in train order
			// (ADR 0060's phase-10 ledger: after M57's ANIMATION_IK_INVALID and M58's UI_MASK_INVALID), an array of its own
			// (TerrainLayerDiagnosticCodes).
			TerrainLayerUnweightedCode,
			TerrainSurfaceUnusedCode,
			// M62 (Scene/NavigationValidation.h, Docs/Decisions/0083-m62-wildlife-crowds.md decision 3G), the first of phase 11's
			// codes in train order (ADR 0060's phase 11 ledger), an array of its own (NavAgentDiagnosticCodes).
			NavAgentInvalidCode,
			// M60 (Scene/CameraLensValidation.h, Docs/Decisions/0081-m60-photo-mode.md decision 3H), appended in train order (ADR
			// 0060's phase 11 ledger: after M62's NAV_AGENT_INVALID, before M59's and M61's), an array of its own
			// (CameraLensDiagnosticCodes).
			RenderCameraLensIgnoredCode,
			// M59 (Scene/DecalValidation.h, Docs/Decisions/0080-m59-decals-and-trails.md decision 3H), appended in train order (ADR
			// 0060's phase 11 ledger: after M62's NAV_AGENT_INVALID and M60's RENDER_CAMERA_LENS_IGNORED, before M61's
			// PARTICLE_SUBEMITTER_INVALID), an array of its own (DecalDiagnosticCodes).
			RenderDecalInvalidCode,
			// M61 (Scene/ParticleWorldValidation.h, Docs/Decisions/0082-m61-weather.md decision 3H), appended in train order (ADR
			// 0060's phase 11 ledger: after M62's, M60's and M59's codes, the last), an array of its own
			// (ParticleWorldDiagnosticCodes).
			ParticleSubemitterInvalidCode,
			// M64 (Scene/VolumetricFogValidation.h, Docs/Decisions/0086-m64-volumetric-light.md decision 3H), appended in train order
			// (ADR 0060's phase 12 ledger: after phase 11's last, M61's PARTICLE_SUBEMITTER_INVALID), an array of its own
			// (VolumetricFogDiagnosticCodes).
			RenderVolumetricFogEmptyCode,
			// M73 (Scene/NavigationValidation.h, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3H), the first of phase
			// 14's codes in train order (ADR 0091's phase 14 ledger: after phase 12's last, M64's RENDER_VOLUMETRIC_FOG_EMPTY), an
			// array of its own (NavPassageDiagnosticCodes), checked inside CheckNavigation after the links' codes.
			NavPassageEmptyCode,
			NavAccessUnknownKeyCode,
			// M72 (Scene/AudioOcclusionValidation.h, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3H),
			// appended in train order (ADR 0091's phase 14 ledger: after M73's), an array of its own (AudioOcclusionDiagnosticCodes).
			AudioOcclusionUnknownLayerCode,
			AudioPortalOneRoomCode,
			AudioOccluderNoColliderCode,
			// M70 (Scene/PhysicsRopes.h, Docs/Decisions/0094-m70-ropes.md decision 3I), appended last in train order (ADR 0091's
			// phase 14 ledger: after M73's two and M72's three), an array of its own (PhysicsRopeDiagnosticCodes).
			PhysicsRopeInvalidCode,
		};

		// The documentation of every code, in ValidatorCodes order (M14, ADR 0022 decision 10): Docs/Reference/Validation.md, the
		// game-debugging skill's error-code table and gate 6 read it. Severity and AutoFixable state what the checks below
		// report; a code is AutoFixable when project.validate {fix} can fix at least some of its diagnostics.
		constexpr std::array ValidatorCodeInfos = {
			ValidationCodeInfo{ SceneNoPrimaryCameraCode, "Warning", true,
				"A scene that has entities has no Primary camera, so it renders through none; an island (a scene a SubScene names) only when a "
				"known world that names it has none either, or none is known (a prefab, or a file that cannot be read), since it renders through "
				"its world's.",
				"Set Primary on the camera the scene renders through or add one with entity.create {components: {Camera: {Primary: true}}}, or give an "
				"island's worlds one; the fix makes a scene's only camera Primary, never an island's, whose own a placement demotes." },
			ValidationCodeInfo{ SceneMultiplePrimaryCamerasCode, "Error", true,
				"Several cameras of one scene are Primary, but a scene renders through exactly one.",
				"Clear Primary on all but one camera; the fix keeps the first Primary camera in scene order." },
			ValidationCodeInfo{ SceneDuplicateUniqueComponentCode, "Error", false,
				"A scene file holds more than one component that is unique per scene (Environment, PostProcess, Sky, Fog, VolumetricFog, "
				"Navigation, Wind, Weather).",
				"Open the scene with scene.open {repair: true}, which keeps the first in canonical order, then scene.save." },
			ValidationCodeInfo{ SceneNonCanonicalOrderCode, "Warning", false,
				"A scene file lists a child entity before its parent, which is not the canonical order.",
				"Open the scene with scene.open {repair: true}, which normalizes the order, then scene.save." },
			ValidationCodeInfo{ SceneInvalidHierarchyCode, "Error", false,
				"A scene file has an entity whose Parent names no entity of the scene or forms a parent cycle.",
				"Open the scene with scene.open {repair: true}, which reparents orphans to the root and cuts cycles, then scene.save." },
			ValidationCodeInfo{ SceneInconsistentPrefabLinkCode, "Error", false,
				"A scene file has a prefab instance member whose PrefabLink does not match its instance root, an OuterPrefabEntityID that "
				"names no enclosing instance, or a nested instance root that records overrides.",
				"Open the scene with scene.open {repair: true}, which unpacks the member, clears the OuterPrefabEntityID or drops the "
				"nested root's overrides, then scene.save, or re-instantiate the prefab." },
			ValidationCodeInfo{ EntityDuplicateIdCode, "Error", false,
				"Two entities of a scene file carry the same ID.",
				"Open the scene with scene.open {repair: true}, which gives the later duplicate a fresh ID, then scene.save." },
			ValidationCodeInfo{ EntityDanglingReferenceCode, "Warning", true,
				"An entity reference field (a component field or a script field override) names no entity of its scene, nor, for an island (a "
				"scene a SubScene names), of every known world that names it (not a prefab or a file that cannot be read), at least one.",
				"Point the reference at an existing entity; the fix in the open scene clears it, but never an island's while a world that names it "
				"holds the entity, is a prefab or cannot be read, or while any file that may name an island cannot be read." },
			ValidationCodeInfo{ ComponentFieldOutOfRangeCode, "Error", false,
				"A component value in a scene file fails the registry's checks: a value out of range, of the wrong type or not finite.",
				"Correct the value in the file, or load it with scene.open {repair: true}, which drops the component, and scene.save." },
			ValidationCodeInfo{ ComponentMissingRequirementCode, "Error", false,
				"A component in a scene file lacks a component it requires on the same entity.",
				"Add the required component to the entity in the file, or load it with scene.open {repair: true}, which drops the component." },
			ValidationCodeInfo{ ComponentConflictCode, "Error", false,
				"A component in a scene file shares its entity with a component it excludes.",
				"Remove one of the two components in the file, or load it with scene.open {repair: true}, which drops the later one." },
			ValidationCodeInfo{ AssetMissingCode, "Error", false,
				"A reference in a scene, material or prefab names an asset handle that no asset has; the type's placeholder stands in.",
				"Restore the asset (edit.undo of its deletion, or from version control) or assign another asset." },
			ValidationCodeInfo{ AssetTypeMismatchCode, "Error", true,
				"A reference names an asset of another type than its field accepts, or a .meta's type or importer disagrees with its source's extension.",
				"Assign an asset of the accepted type; the fix rewrites a mismatching .meta for the importer that takes the source, keeping its handle "
				"(with that importer's default settings)." },
			ValidationCodeInfo{ AssetImportFailedCode, "Error", false,
				"Importing, loading or reading an asset or its .meta failed, or a scene file cannot be loaded at all.",
				"Correct the source file (the message names the failure and its location) or restore it from version control." },
			ValidationCodeInfo{ AssetOrphanMetaCode, "Warning", true,
				"A .meta file has no source file beside it.",
				"Restore the source, or let the fix move the .meta to the trash." },
			ValidationCodeInfo{ AssetDuplicateHandleCode, "Error", true,
				"Several .meta files whose sources exist carry the same asset handle, typically a copied file pair.",
				"Let the fix give every copy but the original a fresh handle." },
			ValidationCodeInfo{ AssetOrphanDependencyCode, "Warning", true,
				"A dependency .meta names an owner asset that is not registered.",
				"Restore the owner asset, or let the fix move the dependency .meta to the trash." },
			ValidationCodeInfo{ AssetTangentsApproximatedCode, "Warning", false,
				"A glTF primitive needs tangents but has no TEXCOORD_0, so its tangents are an arbitrary basis.",
				"Export the model with texture coordinates or with its own tangents." },
			ValidationCodeInfo{ AssetUnsupportedUvSetCode, "Warning", false,
				"A glTF texture is bound to TEXCOORD_2 or a later set, which the engine ignores because meshes have two UV sets (TEXCOORD_0 and TEXCOORD_1).",
				"Bind the texture to TEXCOORD_0 or TEXCOORD_1 in the model, or bake it into one of those UV sets." },
			ValidationCodeInfo{ AssetVertexColorsIgnoredCode, "Warning", false,
				"No longer reported: since GltfImporter version 2 (M23) a glTF primitive's COLOR_0 is imported and multiplies the base colour. The code is kept so it is never reused.",
				"Nothing to fix: no import reports it." },
			ValidationCodeInfo{ AssetContentSkippedCode, "Warning", false,
				"A glTF file holds content the importer skips: cameras, lights, points or lines (or a primitive without positions), GPU instancing, "
				"a texture rotation or an image that is not PNG or JPEG; of skins and animations, more than four joint influences, more than 32 morph "
				"targets, a skin whose joints leave the default scene, a mesh on a joint or one it cannot skin, animation channels of nodes that are "
				"not joints, of weights no Animator plays or repeating a target, an animation left without channels or shorter than 1 ms, and skins, "
				"animations and morph targets under MergeMeshes. The subject names the item.",
				"Rebuild cameras and lights as components, animate other nodes with scripts, parent meshes to nodes that are not joints, and export "
				"at most four influences and 32 morph targets; the message says what each item needs." },
			ValidationCodeInfo{ PathCaseMismatchCode, "Error", true,
				"A .meta or a path matches a file only when letter case is ignored, which resolves differently on other systems.",
				"Use the file's exact spelling; the fix renames a .meta to its source's case." },
			ValidationCodeInfo{ PrefabMissingAssetCode, "Warning", false,
				"A prefab instance names a prefab asset that is not registered; the instance stays fully expanded.",
				"Restore the prefab asset, or unpack the instance (prefab.unpack)." },
			ValidationCodeInfo{ PhysicsNonconvexDynamicCode, "Error", false,
				"A non-convex MeshCollider is on a Dynamic RigidBody, so the body is not created.",
				"Set Convex on the MeshCollider, or make the body Static or Kinematic." },
			ValidationCodeInfo{ PhysicsMixedTriggerCode, "Error", false,
				"The colliders gathered by one RigidBody disagree on IsTrigger, so the body is not created.",
				"Make all of the body's colliders triggers or none, moving triggers to a child entity with its own RigidBody." },
			ValidationCodeInfo{ PhysicsDynamicTriggerCode, "Error", false,
				"A Dynamic RigidBody has only trigger colliders, so the body is not created.",
				"Make the body Kinematic or Static, or clear IsTrigger on its colliders." },
			ValidationCodeInfo{ PhysicsAllDofsLockedCode, "Error", false,
				"A Dynamic RigidBody has all six degrees of freedom locked, so the body is not created.",
				"Unlock at least one axis, or make the body Kinematic or Static." },
			ValidationCodeInfo{ PhysicsInvalidShapeCode, "Error", false,
				"A collider's shape cannot be created (a degenerate hull or mesh, or a scale the shape does not allow), so the body is not created.",
				"Correct the collider's size or scale, or use a mesh with a valid volume." },
			ValidationCodeInfo{ PhysicsAdjacentStaticBodiesCode, "Warning", true,
				"Two static bodies touch or nearly touch, so a rolling body bumps at their seam.",
				"Join them into one static compound; the fix adds a Static RigidBody to their nearest common ancestor." },
			ValidationCodeInfo{ PhysicsUnknownLayerCode, "Error", false,
				"A RigidBody or CharacterController names a layer that Physics.Layers does not declare; it uses layer Default.",
				"Declare the layer in Physics.Layers with project.setSettings, or name a declared layer." },
			ValidationCodeInfo{ PhysicsNonuniformScaleCode, "Warning", false,
				"A sphere or capsule collider is under a non-uniform world scale and uses its largest axis.",
				"Give the entity and its ancestors a uniform scale, or use a box or convex mesh collider." },
			ValidationCodeInfo{ PhysicsDynamicUnderMovingParentCode, "Warning", false,
				"A Dynamic RigidBody is below an ancestor that moves on its own, and it simulates in world space without following it.",
				"Move the dynamic body out from under the moving ancestor, or make it Kinematic." },
			ValidationCodeInfo{ PhysicsLimitExceededCode, "Warning; Error at the limit", false,
				"A scene would create more physics bodies than the world's limit, or more than 90 % of it.",
				"Merge colliders into compound bodies or remove bodies so the count stays below the limit." },
			ValidationCodeInfo{ ScriptCompileErrorCode, "Error", false,
				"A script does not compile, its load-time module code fails, or a require does not resolve.",
				"Correct the script at the reported line (script.check reports the same finding)." },
			ValidationCodeInfo{ ScriptTypeErrorCode, "Error; Warning for a Luau lint warning", false,
				"The strict type checker reports a finding in a script other than a syntax error (a type error, an unsupported type function, a require it cannot resolve); one of Luau's lint warnings (an unused local, two statements on one line) is a Warning.",
				"Correct the script at the reported range (script.check reports the same finding)." },
			ValidationCodeInfo{ ScriptNotBehaviourCode, "Error", false,
				"A Script component names a script that is a Module or a TestSuite rather than a Behaviour.",
				"Assign a script that returns Script.Define." },
			ValidationCodeInfo{ ScriptUnknownOverrideCode, "Error", false,
				"A Script component overrides a field its script does not declare; the override is preserved.",
				"Remove the override, or rename it to a declared field." },
			ValidationCodeInfo{ ScriptFieldMismatchCode, "Error", false,
				"A Script component's field override does not match the declared type or constraints; the declared default is used.",
				"Correct the override to match its declared type and constraints." },
			ValidationCodeInfo{ InputUnknownActionCode, "Error", false,
				"A string literal passed to an Input action function names no action of Input.Actions.",
				"Declare the action in Input.Actions with project.setSettings, or correct the literal." },
			ValidationCodeInfo{ AudioNoListenerCode, "Warning", false,
				"A scene has spatial AudioSources but no primary AudioListener and no primary camera, so they are heard from the origin; an island "
				"(a scene a SubScene names) only when a known world that names it has neither, or none is known (a prefab, or a file that cannot "
				"be read), since it is heard from its world's.",
				"Add an AudioListener with Primary to the camera or the player." },
			ValidationCodeInfo{ AudioMultiplePrimaryListenersCode, "Warning", true,
				"Several active AudioListeners are Primary; the first in canonical order is used.",
				"Clear Primary on all but one AudioListener; the fix clears it on every later one." },
			ValidationCodeInfo{ RenderNoLightingCode, "Warning", false,
				"A scene has non-emissive meshes but no light or ambient illumination, so they render black.",
				"Add a light, or raise the environment's effective illumination." },
			ValidationCodeInfo{ RenderLightLimitExceededCode, "Warning", false,
				"A scene has more enabled lights than one view shades (the project's Rendering.MaxShadedLights: 256, 512, 1024 or 2048).",
				"Raise Rendering.MaxShadedLights, disable or remove lights, or keep fewer of them in view at once." },
			ValidationCodeInfo{ RenderSpotShadowBudgetCode, "Warning", false,
				"A scene has more than 16 shadow-casting spot lights, more than one view shadows.",
				"Turn off shadows on less important spot lights, or keep fewer of them in view at once." },
			ValidationCodeInfo{ BuildStartSceneMissingCode, "Error", false,
				"StartScene names no scene file.",
				"Create the scene with scene.new, or set StartScene to an existing scene with project.setSettings." },
			ValidationCodeInfo{ BuildSceneMissingCode, "Error", true,
				"An Export.BuildScenes entry names no scene file.",
				"Create the scene with scene.new; the fix removes the entry." },
			ValidationCodeInfo{ TestSuiteInvalidCode, "Error", false,
				"A Testing.Suites entry names a script that is not a TestSuite, or a scene that is not a registered Scene asset.",
				"Assign a script that returns Test.Suite, and create the scene or leave Scene empty for an empty test scene." },
			ValidationCodeInfo{ ScriptComputedAssetLoadCode, "Warning", false,
				"With Export.PruneUnreferenced on, a script below Assets/ that Export.Exclude leaves in passes Assets.Load a reference it computes, "
				"which a pruned export cannot follow, so an asset only that call names is left out of Game.pak. A script that Export.Exclude leaves "
				"out is not checked, even when a testing export packages it as test content.",
				"Pass the path as a string literal, reference the asset from a component or a script field, or turn Export.PruneUnreferenced off." },
			ValidationCodeInfo{ PrefabCycleCode, "Error", false,
				"A prefab nests itself, directly or through other prefabs.",
				"Remove the nested instance that closes the cycle from one of the prefab files, then reimport it." },
			ValidationCodeInfo{ SpriteUnknownSortingLayerCode, "Warning", false,
				"A SpriteRenderer or TilemapRenderer names a sorting layer that SortingLayers.Layers does not declare; it draws in the first layer.",
				"Declare the layer with project.setSettings, or correct the name." },
			ValidationCodeInfo{ SpriteFrameOutOfRangeCode, "Warning", false,
				"A SpriteRenderer's Frame is not an index of its sprite sheet's frames; it draws nothing.",
				"Set Frame below the sheet's frame count, or add the frame to the sheet." },
			ValidationCodeInfo{ SpriteUnknownClipCode, "Warning", false,
				"A SpriteAnimator's Clip names no clip of its SpriteRenderer's sprite sheet; it plays nothing.",
				"Name a clip of the sheet, add the clip, or clear Clip." },
			ValidationCodeInfo{ Physics2DMixedWorldsCode, "Error", false,
				"An entity holds both 2D and 3D physics components; it stays in the 3D world and its 2D components make no body.",
				"Remove the components of the world it does not belong to, or split the entity." },
			ValidationCodeInfo{ Physics2DOffPlaneCode, "Warning", false,
				"A 2D body's world rotation is not a rotation about Z alone; the body takes its rotation about Z.",
				"Rotate the entity and its ancestors about Z only." },
			ValidationCodeInfo{ TilemapFrameOutOfRangeCode, "Warning", false,
				"A Tilemap's palette entry names a frame its sprite sheet does not have; the cells holding it draw nothing.",
				"Set the entry's Frame below the sheet's frame count, add the frame to the sheet, or repaint the cells." },
			ValidationCodeInfo{ SpriteFrameOutsideTextureCode, "Warning", false,
				"A sprite sheet's frame extends past its texture's size, or a Tilemap's palette entry names such a frame; the sprite or the tiles "
				"sample the texture's edge texels there.",
				"Keep the frame's X + Width within the texture's width and Y + Height within its height, reimport the texture at the size the "
				"frames expect, or name another frame." },
			ValidationCodeInfo{ UiElementWithoutCanvasCode, "Warning", false,
				"A UI element (an entity with UiRect) has no UiCanvas on an ancestor, so it is never laid out or drawn.",
				"Move it below a canvas, or add a UiCanvas to its root." },
			ValidationCodeInfo{ UiImageFrameOutOfRangeCode, "Warning", false,
				"A UiImage's Frame is not an index of its sprite sheet's Frames, so it draws nothing.",
				"Set Frame below the sheet's frame count, or add the frame to the sheet." },
			ValidationCodeInfo{ UiWidgetPartInvalidCode, "Warning", false,
				"A UiToggle's Graphic, a UiSlider's Fill or Handle, a UiScrollView's Content, or a UiTextInput's TextElement or Placeholder "
				"names an entity that is not a UI element below the widget in its canvas, so the widget ignores it.",
				"Name an element below the widget, or clear the reference." },
			ValidationCodeInfo{ RenderPointShadowBudgetCode, "Warning", false,
				"More than 16 shadow-casting point lights are enabled in the scene; each view shadows the 16 most important (the four most "
				"important at full resolution, the rest at half) and lights the others without shadows.",
				"Turn off CastShadows on less important point lights, or keep fewer of them in view at once." },
			ValidationCodeInfo{ AnimationNoAnimatorCode, "Warning", false,
				"A SkinnedMesh's mesh has a skin, but no Animator is on its entity or an ancestor; it draws its bind pose.",
				"Add an Animator with the mesh's Skeleton to the entity or an ancestor, or remove the SkinnedMesh." },
			ValidationCodeInfo{ AnimationSkeletonMismatchCode, "Warning", false,
				"A SkinnedMesh's mesh skin addresses more joints than its Animator's Skeleton holds; it draws its bind pose.",
				"Set the Animator's Skeleton to the skin the mesh was imported with." },
			ValidationCodeInfo{ GraphInvalidCode, "Error", false,
				"A visual-scripting graph (a .graph source) does not read or breaks a rule of the node library: an unknown kind or pin, a link "
				"between incompatible pins, a second link into a data input, a cycle, a literal its input does not take, an input left "
				"unlinked, a Flow.IfNotNil Result read where it may be nil, a loop's Index or Element read off its Body flow into an "
				"input that needs a value, a flow nested more than 64 blocks deep or a transpiled text larger than 8 MiB; it does not "
				"import.",
				"Correct the graph at the node and JSON pointer the finding names with the graph edit methods; graph.read lists the same "
				"findings." },
			ValidationCodeInfo{ GraphUnreachableNodeCode, "Warning", false,
				"A visual-scripting graph's statement node is reached by no event's flow, so it never runs.",
				"Link it into an event's flow with graph.connect, or remove it with graph.removeNodes." },
			ValidationCodeInfo{ ProbeNotBakedCode, "Warning", false,
				"An IrradianceVolume or ReflectionProbe has no Data, or its Data does not load; it lights nothing.",
				"Bake the scene's lighting with lighting.bake (the editor's Bake Lighting) and save the scene." },
			ValidationCodeInfo{ TerrainNoHeightfieldCode, "Warning", false,
				"A Terrain has no Heightfield, or its Heightfield does not load; it draws nothing, and its TerrainCollider makes no body.",
				"Assign a heightfield (asset.create {type: \"Heightfield\"} or terrain.importHeightmap)." },
			ValidationCodeInfo{ TerrainSplatNotRawCode, "Warning", false,
				"A Terrain's SplatMap is not imported as a data texture (Usage Linear and Compression None): its weights are decoded as sRGB "
				"colour or blurred by block compression, and terrain.edit cannot paint it.",
				"Set the splat map's Usage to Linear and its Compression to None with asset.setImportSettings." },
			ValidationCodeInfo{ InputInvalidActionCode, "Error", false,
				"An input action of Input.Actions that play.start refuses: an unknown binding name, a stick axis among a button list "
				"(Bindings, Positive, Negative), a Gamepad that is not a gamepad axis, or a field its type does not have. The project "
				"does not play until it is fixed.",
				"Correct the binding at the reported field with project.setSettings, which refuses a patch of Input that leaves an "
				"action invalid; a trigger (Gamepad.LeftTrigger, Gamepad.RightTrigger) is a button binding, a stick belongs in an "
				"Axis action's Gamepad." },
			ValidationCodeInfo{ ParticleFrameOutOfRangeCode, "Warning", false,
				"A ParticleLook's flipbook range (FirstFrame, and FrameCount frames or to the sheet's last) is empty or ends past its "
				"SpriteSheet's frames; the emitter's particles draw nothing.",
				"Keep FirstFrame and FirstFrame + FrameCount within the sheet's frame count (FrameCount 0 runs to its last frame), or add "
				"the frames to the sheet." },
			ValidationCodeInfo{ NavMeshNotBakedCode, "Warning", false,
				"A scene's Navigation component has no NavMesh, or its NavMesh does not load; every navigation query finds nothing.",
				"Bake the scene's navigation with navigation.bake (the editor's Bake Navigation) and save the scene." },
			ValidationCodeInfo{ NavMeshStaleCode, "Warning", false,
				"A scene's static colliders, NavModifiers, NavLinks, NavPassages (their boxes and costs) or Navigation settings, or a world "
				"scene's saved SubScene islands, "
				"changed after its navigation mesh was baked, or its bake input can no longer be read (an unknown layer, a setting out of "
				"range, an island that does not load); queries follow the old mesh.",
				"Bake the scene's navigation again with navigation.bake (the editor's Bake Navigation) and save the scene." },
			ValidationCodeInfo{ PhysicsSurfaceUnusedCode, "Warning", false,
				"A ColliderSurface applies to no collider: its entity holds no solid collider of a body the scene creates (no collider "
				"component, triggers only, a CharacterController's capsule, 2D colliders only, or the colliders of a body a composition error "
				"refuses: PHYSICS_MIXED_TRIGGER, PHYSICS_DYNAMIC_TRIGGER, PHYSICS_NONCONVEX_DYNAMIC, PHYSICS_ALL_DOFS_LOCKED, "
				"PHYSICS_LIMIT_EXCEEDED), so its friction, restitution and surface velocity change no contact.",
				"Give the entity a BoxCollider, SphereCollider, CapsuleCollider, MeshCollider or TerrainCollider that is not a trigger (a "
				"ColliderSurface applies to the colliders on its own entity only, never to its descendants'), or remove the ColliderSurface." },
			ValidationCodeInfo{ PhysicsJointInvalidCode, "Error", false,
				"A joint (HingeJoint, SliderJoint, DistanceJoint, FixedJoint, PointJoint, SwingTwistJoint, ConeJoint, SixDofJoint, PathJoint, "
				"PulleyJoint, GearJoint or RackAndPinionJoint) cannot be made: no RigidBody with a collider at or above its entity, a "
				"ConnectedBody that names no entity or resolves to no body, an end under a CharacterController or a RigidBody2D, both ends one "
				"body, a zero Axis, equal limits while UseLimits holds without a LimitFrequency or a SixDofJoint's Limited axis crossed, a "
				"MinDistance above MaxDistance, a coupling's Hinge or ConnectedHinge naming no HingeJoint (hinge), its Slider naming no "
				"SliderJoint (slider), both names one joint or the two joints on one body (coupled), a TwistMinAngle above TwistMaxAngle "
				"(twist), a path that cannot be followed (path), or a pulley's MaxLength that is neither -1 nor at least 0, or its MinLength "
				"above its MaxLength (pulley); the joint is not created and its bodies simulate unjoined.",
				"Correct the field or the hierarchy the finding names: put the joint on a RigidBody's entity or a child of it, name another "
				"body (or null for the world) in ConnectedBody, give Axis a direction, separate the limits (a FixedJoint for a joint that does "
				"not move) or give them a LimitFrequency, set MinDistance at or below MaxDistance, name a HingeJoint's or SliderJoint's entity "
				"on another body in a coupling, order the twist limits, give the path two or more distinct points with nonzero tangents and "
				"normals across them, or give a pulley a MaxLength of -1 or at least 0 and a MinLength at or below it." },
			ValidationCodeInfo{ AnimationAttachmentInvalidCode, "Warning", false,
				"A BoneAttachment cannot attach its entity to a joint of the Animator's Skeleton (a bone), or its entity's physics fights the "
				"placement: no Animator above the entity, an empty Bone, a Skeleton without the joint Bone names (with up to three close joint "
				"names), at run time an Animator without a pose, a CharacterController or a Dynamic RigidBody on the entity, or solid colliders "
				"that move with it and form no Kinematic body of its own. An entity that is not attached keeps its Transform.",
				"Make the entity a descendant of the Animator's entity (a model instance's armature), set Bone to a joint name exactly as the "
				"model names it, and give an attached entity with solid colliders a Kinematic RigidBody of its own; a held object holds no "
				"CharacterController or Dynamic RigidBody." },
			ValidationCodeInfo{ RenderReflectionInvalidCode, "Warning", false,
				"A PlanarReflection reflects nothing or not on its glass: its entity has no MeshRenderer with a Mesh, or its mesh's bounds "
				"reach farther than 5 cm from its plane (usually a Normal along the wrong axis, or a mesh too thick to be one glass). A "
				"PlanarReflection on an entity with a Water mirrors the water's base plane and is never reported.",
				"Put the PlanarReflection on the entity whose MeshRenderer draws a flat glass, and set its Normal to the glass's facing axis and "
				"Offset to its surface (the finding names the axis along which the mesh is thinnest and that face's Offset; the built-in Quad "
				"faces +Z, the Plane +Y)." },
			ValidationCodeInfo{ SceneStaticMovesCode, "Warning", false,
				"A static entity (Static on it or on an ancestor's subtree) has a component that moves it every tick: a Dynamic or Kinematic "
				"RigidBody, a CharacterController, a BoneAttachment, an Animator whose RootMotion is Apply, a VehicleWheel or a NavAgent whose Move is "
				"Engine. It moves correctly, but "
				"rebuilds its static cell each tick and renders without interpolation.",
				"Move the moving entity out of the static subtree, or give it (or the root of its moving part) a Static with Scope NotStatic." },
			ValidationCodeInfo{ PhysicsMassUnusedCode, "Warning", false,
				"A MassProperties changes no body: its entity's RigidBody makes no Dynamic body (it is Static or Kinematic, its colliders are "
				"triggers, or the scene creates no body for it), so its centre-of-mass offset and inertia scale are not used.",
				"Set the RigidBody's Type to Dynamic and give the entity a solid collider, or remove the MassProperties." },
			ValidationCodeInfo{ PhysicsVehicleInvalidCode, "Error", false,
				"A WheeledVehicle cannot be made: its RigidBody makes no Dynamic body, it has no VehicleWheel below it or more than sixteen, a wheel "
				"is on the vehicle's own entity or under another RigidBody or a CharacterController, a solid collider is on or below a wheel, or "
				"its fields contradict each other (a suspension, the engine's RPM, the gears and shift points, a differential or anti-roll bar "
				"naming a wheel that is not the vehicle's, torque shares that do not sum to 1, or a curve whose X does not increase); the "
				"vehicle is not created and its body moves as a plain body.",
				"Correct what the finding's Subject names: a Dynamic RigidBody with a solid chassis collider (body), a child entity with a "
				"VehicleWheel per wheel (wheels, wheel), no collider on a wheel (collider), or the field the finding names (suspension, engine, "
				"transmission, differential, bar, curve)." },
			ValidationCodeInfo{ SkyLightInvalidCode, "Warning", false,
				"A Sky's Sun or Moon names no usable light: its Sun names an entity without a DirectionalLight or a disabled one, its Sun is "
				"null in a scene without an enabled DirectionalLight (the sky then has no sun), or its Moon is its Sun's entity (no moon is "
				"drawn). A Sun or Moon naming no entity is ENTITY_DANGLING_REFERENCE's.",
				"Set Sun to the entity of the scene's sun DirectionalLight (or null for the first DirectionalLight in the scene), and Moon to "
				"a second entity, normally a dim DirectionalLight turned toward the moon (or null for no moon)." },
			ValidationCodeInfo{ SkyEnvironmentIgnoredCode, "Warning", false,
				"An Environment is beside a Sky in one scene: the Sky lights the scene and draws its sky, so the Environment is unused.",
				"Remove the Environment (or disable its entity) to light the scene with the Sky, or remove the Sky to light it with the "
				"Environment's map." },
			ValidationCodeInfo{ ProbeNotRelightableCode, "Warning", false,
				"Under a Sky, an IrradianceVolume was baked without the Sky (its data has no relight block), or a ReflectionProbe lies in no "
				"relightable IrradianceVolume: the sky does not relight it, so it keeps its bake's light as the sun turns.",
				"Bake the scene's lighting under its Sky with lighting.bake (the editor's Bake Lighting), with an IrradianceVolume around each "
				"ReflectionProbe, then save the scene." },
			ValidationCodeInfo{ AssetLodInvalidCode, "Warning", false,
				"The glTF importer dropped a level of detail, the import still succeeding: an authored level whose submesh count or materials differ "
				"from level 0's, a fifth level or later (or one the LodScreenSizes setting gives no switch size), a gap in the <name>_LOD<n> names, a "
				"level node or level 0 node without a mesh, an authored level of a skinned or morphed mesh or of a mesh an earlier group already gave "
				"levels, a generated level that keeps more than 90 % of the triangles before it or none, or authored levels under MergeMeshes. An "
				"MSFT_lod extension that is not an object with an \"ids\" array of node indices, an id out of range or naming its own node or a node of "
				"another group, and an MSFT_screencoverage that is not decreasing screen sizes are reported under it too, the rest of the file still "
				"importing. The subject names the level node, the generated level, or the extension or id.",
				"Author each level with level 0's primitives and materials, number <name>_LOD0, _LOD1, ... without gaps, at most four after level 0; "
				"author a skinned mesh's or a leaf card tree's far levels instead of generating them (or Generate with a larger LodMaxError), then "
				"reimport." },
			ValidationCodeInfo{ WaterInvalidCode, "Warning", false,
				"A Water is pitched, rolled, sheared or mirrored (its world matrix is not a yaw, a positive X and Z scale and a translation), so "
				"it draws and samples level at its yaw; or it is an Ocean after the scene's first, which is neither drawn nor sampled.",
				"Turn the water only about +Y and give it a positive X and Z scale (its ancestors' too); keep one Ocean a scene and make other "
				"waters Rectangles." },
			ValidationCodeInfo{ WaterWavesTooSteepCode, "Warning", false,
				"A Water's waves at its WaveScale would fold the surface (the sum of Steepness times wave number times amplitude exceeds 0.9), so "
				"every wave's Steepness is scaled down by the factor the finding names.",
				"Lower the Steepness or the Amplitude of the short waves, or the WaveScale, until the finding clears." },
			ValidationCodeInfo{ PhysicsBuoyancyInvalidCode, "Warning", false,
				"A Buoyancy floats nothing: its RigidBody is not Dynamic or makes no body with a solid collider, or its Water names no entity "
				"with a Water. At run time the physics skips it and reports it once.",
				"Make the RigidBody Dynamic with a box, sphere, capsule or convex mesh collider that is not a trigger, and set Water to an entity "
				"with a Water component or to null." },
			ValidationCodeInfo{ SubSceneInvalidCode, "Warning", false,
				"A SubScene anchor can never load its island: its Scene is null, it is a Distance anchor whose Source names no entity of the scene, "
				"or its Proxy is the anchor or an ancestor of it, which the engine would disable with the island.",
				"Set SubScene.Scene to the island's scene, SubScene.Source to the moving entity (or make the anchor Manual), and the Proxy to a "
				"silhouette entity outside the anchor's ancestors." },
			ValidationCodeInfo{ SubSceneNestedCode, "Error", false,
				"A scene a SubScene names holds a SubScene (a world naming itself included): sub-scenes nest one level, so a placement leaves the "
				"inner anchor out.",
				"Move the anchor into the world scene, or stop naming that scene from a SubScene." },
			ValidationCodeInfo{ SubSceneSettingsIgnoredCode, "Warning", false,
				"A scene a SubScene names holds a scene setting its world keeps (Environment, Sky, PostProcess, Fog, VolumetricFog, Navigation, Wind, "
				"Weather, an Ocean Water), which a placement leaves out, or a primary Camera or AudioListener, which it places as non-primary; one finding per "
				"component.",
				"Keep it for playing or editing the island alone, or move the setting into the world scene." },
			ValidationCodeInfo{ NavLinkInvalidCode, "Warning", false,
				"A NavLink names an agent type the scene's Navigation component lacks, lies beyond the navigation grid's reach (16,384 m from "
				"the origin along X or Z), has ends more than one navigation tile apart, or the scene's current navigation mesh holds it for "
				"none of its agent types because the bake could not join an end to the mesh. A world scene's bake gathers its SubScene islands' "
				"NavLinks, so each is checked as the bake places it and reported on its anchor, naming the island and the link's path in it.",
				"Name the Navigation component's agent types, keep both ends within 16,384 m of the origin, bring End within a tile of the "
				"entity, and put both ends on the mesh within the link's Radius and the agent types' MaxStep; then bake again." },
			ValidationCodeInfo{ FoliageInvalidCode, "Warning", false,
				"A Foliage's instances hold a layer the component does not define (past its Layers), or a layer whose Mesh is null: those instances "
				"draw and collide nothing.",
				"Add the missing layer to the Foliage or set the layer's Mesh; or clear the layer's instances with foliage.edit {tool: \"Clear\"}." },
			ValidationCodeInfo{ FoliageOffTerrainCode, "Warning", false,
				"Some instances of a Foliage layer stand outside the terrain, or more than 1 cm off its surface less the layer's SinkDepth: a resculpt "
				"left them where they were, so they float or sink.",
				"Snap them back onto the surface with foliage.edit {tool: \"Snap\", layer}, or erase them." },
			ValidationCodeInfo{ RenderCameraTargetInvalidCode, "Warning", false,
				"A CameraTarget is on a Primary camera (a target camera never renders the game view), a UiRawImage's Camera names an entity "
				"without a Camera and a CameraTarget (it draws its Color), or a UiRawImage has both a Texture and a Camera (the Camera wins).",
				"Clear Primary on the target camera and give the scene another primary camera; point the raw image at a camera with a "
				"CameraTarget; clear the raw image's Texture or its Camera." },
			ValidationCodeInfo{ RenderLayerUnknownCode, "Warning", false,
				"A RenderLayer's Layer, or a name in a CameraLayers' Layers, is not one of the project's RenderLayers.Layers: the entity draws in "
				"Default, and the camera ignores the name.",
				"Declare the layer with project.setSettings {patch: {RenderLayers: {Layers: [...]}}}, or correct the name." },
			ValidationCodeInfo{ AnimationIkInvalidCode, "Warning", false,
				"An AnimatorIk cannot pose what it names: a joint its Animator's Skeleton lacks, a limb whose Root, Mid and Tip are not a chain of "
				"ancestors, a grounded limb without a Ground.Pelvis, a Ground.Layers name the project does not declare, or a LookAt naming a neck "
				"or eyes without a Head; what it names is left animated.",
				"Name the joints exactly as Animator:GetJointNames lists them, set Ground.Pelvis to the hips, declare the layer in Physics.Layers "
				"with project.setSettings, or set LookAt.Head." },
			ValidationCodeInfo{ UiMaskInvalidCode, "Warning", false,
				"A UiMask of shape Image is on an element with no image to mask by (no UiImage or UiRawImage, a UiImage without a Sheet, a "
				"UiRawImage without a Texture or showing a Camera): it masks by its rectangle.",
				"Give the element a UiImage with a Sheet or a UiRawImage with a Texture, or set UiMask.Shape to Rectangle or Ellipse." },
			ValidationCodeInfo{ TerrainLayerUnweightedCode, "Warning", false,
				"A Terrain holds layers 5 to 8 but no SplatMap2, which alone weighs them, so they never show and no cell takes them; or it has a "
				"SplatMap2 but at most four layers, so the map weighs nothing.",
				"Paint one of the layers past the fourth with terrain.edit {tool: \"Paint\", layer: 4 to 7}, which makes the SplatMap2; or remove "
				"those layers, or add the layers a SplatMap2 weighs, or clear it." },
			ValidationCodeInfo{ TerrainSurfaceUnusedCode, "Warning", false,
				"A TerrainLayer names a Surface that no contact can use: its Terrain's entity has no TerrainCollider, or a splat map is not a raw "
				"data texture, so the collider's cells carry no layers and the collider's surface applies everywhere.",
				"Add a TerrainCollider to the Terrain's entity, or import its splat maps with Usage Linear and Compression None "
				"(asset.setImportSettings)." },
			ValidationCodeInfo{ NavAgentInvalidCode, "Warning", false,
				"A NavAgent cannot move as its Move says: an Engine agent in a scene without a Navigation component (an island's: in a world that "
				"names it without one), an AgentType the Navigation component lacks, a Character agent without a CharacterController (the crowd "
				"leaves it out), an Engine agent whose Transform the physics writes (a CharacterController or a Dynamic RigidBody), or a "
				"NavObstacle on the agent's entity (the crowd leaves the obstacle out).",
				"Add and bake a Navigation component, name one of its agent types, add the CharacterController or set Move to the one that moves "
				"the entity, or move the NavObstacle to another entity." },
			ValidationCodeInfo{ RenderCameraLensIgnoredCode, "Warning", false,
				"A CameraLens draws nothing: its DepthOfField is on but its camera is orthographic (depth of field needs a perspective camera), "
				"or its camera renders a Simple texture view (CameraTarget.Path Simple), which applies no lens.",
				"Give the camera a Perspective projection or turn CameraLens.DepthOfField off; for a camera target, set CameraTarget.Path to Full "
				"or remove the CameraLens." },
			ValidationCodeInfo{ RenderDecalInvalidCode, "Warning", false,
				"A Decal or DecalSet has no Material, so it draws nothing; or the scene's decals name more than sixteen materials, and a view "
				"draws the decals of at most sixteen materials at once, dropping the rest.",
				"Assign the decal's Material; share materials between decals so a scene names at most sixteen." },
			ValidationCodeInfo{ ParticleSubemitterInvalidCode, "Warning", false,
				"A ParticleWorld's SubEmitter names an entity that is not in the scene, holds no ParticleEmitter, or is the ParticleWorld's own "
				"entity: its contacts sub-emit nothing.",
				"Set ParticleWorld.SubEmitter to another entity with a ParticleEmitter (the splash), or to null." },
			ValidationCodeInfo{ RenderVolumetricFogEmptyCode, "Warning", false,
				"A VolumetricFog's Fog holds no medium within its reach (Density and HeightDensity both 0, or StartDistance at or beyond its "
				"MaxDistance): the volume's pass runs and draws nothing.",
				"Give the Fog a Density or HeightDensity above 0 (a storm ramps Fog.Density), or raise MaxDistance past the Fog's StartDistance; "
				"or remove the VolumetricFog." },
			ValidationCodeInfo{ NavPassageEmptyCode, "Warning", false,
				"The scene's navigation mesh holds no polygon or link of a NavPassage for any agent type, so opening and closing it changes "
				"nothing: a doorway narrower than twice an agent type's Radius (eroded away), a box that misses the floor, or a passage added "
				"since the bake (with NAV_MESH_STALE). A world's islands' passages are reported on their anchors.",
				"Make the passage's box reach below the doorway's floor and across its threshold, widen the doorway, then bake again with "
				"navigation.bake." },
			ValidationCodeInfo{ NavAccessUnknownKeyCode, "Warning", false,
				"A NavAccess names a key (in Keys or Avoid) that no NavPassage of the scene holds, or an AvoidPassages entity that holds no "
				"NavPassage, so it passes or avoids nothing; a world's islands' passages count, and its islands' NavAccesses are reported on their "
				"anchors. An island scene alone is not checked, since its keys may name its worlds' passages.",
				"Name a Key a NavPassage of the scene holds, or an entity with a NavPassage, or remove the entry." },
			ValidationCodeInfo{ AudioOcclusionUnknownLayerCode, "Warning", false,
				"A name in the project's Audio.Occlusion.Layers, or a key of its Audio.Occlusion.LayerMaterials, is not one of Physics.Layers: "
				"the occlusion ignores the entry (an occluding-layer list of unknown names only occludes nothing).",
				"Correct the name, or declare the layer in Physics.Layers, with project.setSettings." },
			ValidationCodeInfo{ AudioPortalOneRoomCode, "Warning", false,
				"An AudioPortal's two sides (its centre plus and minus its half depth along its Z) lie in one AudioRoom, or both outside every "
				"room, or it has no depth: it joins no two rooms, so no sound passes through it.",
				"Place the portal in the doorway with its Z through the wall and HalfExtents.z about half the wall's thickness, so each side lies "
				"in its own room (or one side outdoors), or shrink the AudioRoom boxes to the rooms." },
			ValidationCodeInfo{ AudioOccluderNoColliderCode, "Warning", false,
				"An AudioOccluder's entity holds no solid collider of a body the scene creates, is no such body's entity and holds no Foliage "
				"(whose instances' bodies name its entity): no occlusion cast crosses anything it names, so it muffles nothing (only physics "
				"colliders occlude).",
				"Put the AudioOccluder on the wall's collider entity, on its body's entity or on a Foliage's entity, or give the entity a "
				"collider that is not a trigger." },
			ValidationCodeInfo{ PhysicsRopeInvalidCode, "Error", false,
				"A Rope cannot be made: no RigidBody with a collider and no solid collider at or above its entity, a ConnectedBody "
				"that names no entity or resolves to no body, an end under a CharacterController or a RigidBody2D, both ends one body, or a "
				"Length outside [MinLength, MaxLength] (or a MinLength above MaxLength); the rope is not created. In play, also a rope the "
				"physics refuses (Subject \"refused\").",
				"Correct the field or the hierarchy the finding names: put the rope on a RigidBody's entity or a child of it (or on or below a "
				"static collider), name another body in ConnectedBody (or null for a world point), hang a Dynamic body on the rope in place of a "
				"character, or set MinLength at or below MaxLength and Length between them." },
		};

		// The code documentation lists exactly the codes, in order.
		consteval bool CodeInfosMatchCodes()
		{
			if (ValidatorCodeInfos.size() != ValidatorCodes.size())
				return false;
			for (size_t index = 0; index < ValidatorCodes.size(); ++index)
			{
				if (ValidatorCodeInfos[index].Code != ValidatorCodes[index])
					return false;
			}
			return true;
		}
		static_assert(CodeInfosMatchCodes(), "ValidatorCodeInfos must document every code of ValidatorCodes, in the same order");

		// The codes of ValidatorCodes that nothing reports any more (GetRetiredCodes), in its order.
		constexpr std::array RetiredCodes = {
			AssetVertexColorsIgnoredCode, // M23: GltfImporter version 2 imports COLOR_0 (Docs/Decisions/0034-m23-contract.md decision 18)
		};

		// The import diagnostics the asset manager records for an asset (the scan's come from the validator's own scan).
		constexpr std::array ImportDiagnosticCodes = {
			AssetImportFailedCode,
			AssetTangentsApproximatedCode,
			AssetUnsupportedUvSetCode,
			AssetVertexColorsIgnoredCode,
			AssetContentSkippedCode,
			// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3I).
			AssetLodInvalidCode,
		};

		constexpr std::string_view FixLabel = "Fix Validation Issues";
		constexpr std::string_view StructuralHint = "scene.open {repair: true}, then scene.save";
		constexpr std::string_view ComponentHint =
			"correct the value in the file, or load it with scene.open {repair: true} (which drops the component) and scene.save";
		constexpr std::string_view RepairedSuffix = " (repaired: ";

		// Where a diagnostic is, before its id is computed.
		struct DiagnosticSite
		{
			std::string File{};
			std::string Entity{};
			std::string Component{};
			std::string Field{};
			std::string Subject{};
		};

		// Which scene a check reads, which decides whether its problems are fixable and how a hint says to fix them.
		enum class CheckedSceneKind : uint8_t
		{
			Addressed, // the addressed open scene, which project.validate {fix} fixes
			OtherOpen, // another open scene, checked in memory (M20): fixed by addressing it
			File       // a scratch copy of a scene file that no tab holds: fixed by opening it
		};

		// What validation knows of a world (ADR 0079 decision 1 item 2 and the p11s-validate review's decisions).
		enum class IslandWorldKind : uint8_t
		{
			Scene,      // a scene, open or read from its file: its entities, waters, camera and listener are known
			Unreadable, // a scene or prefab file that may name the island and cannot be read, parsed or loaded: nothing is known
			Prefab      // a prefab asset holding the anchor: a session may place it in any scene, so its world is not known
		};

		// One world whose SubScene anchors name an island (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 2):
		// what the island's checks read of it, since a placement creates the island in the world's one scene, keeping the
		// island's references out of it and demoting its own primary camera and listener (Scene/SubScenes.h). Only a Scene's
		// members are known; an Unreadable or Prefab world holds no known entity, water, camera or listener, and so neither
		// meets nor lacks what an island needs (FindLackingWorlds).
		struct IslandWorld
		{
			std::string File{}; // the world's project-relative path; empty for an open scene never saved
			std::string Name{}; // how a message names it: its quoted path, NameOpenScene's words for an unsaved scene, or
								// "the prefab '<path>'"
			IslandWorldKind Kind = IslandWorldKind::Scene;
			std::string Error{};           // Unreadable: why the file cannot be read, parsed or loaded
			std::set<UUID> Entities{};     // the ids of its entities
			std::set<UUID> Waters{};       // the ids of its entities that hold a Water (a Buoyancy's Water resolves to one)
			bool HasPrimaryCamera = false; // FindPrimaryCamera finds one: the view the placed island renders through
			bool HasListener = false;      // SelectAudioListener finds one: what the placed island's spatial sources are heard from
			// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3G): the agent types of the Navigation component its bake reads
			// (the first, in canonical order, on an effectively enabled entity), which the placed island's agents walk; nullopt
			// without one.
			std::optional<std::vector<std::string>> NavAgentTypes{};

			[[nodiscard]] bool IsKnown() const { return Kind == IslandWorldKind::Scene; }
		};

		// The worlds of every island (FindIslandWorlds), each world kept once (the review's finding 5): Worlds in the order they
		// were found; ByIsland, by the island's project-relative path, the indices of the worlds that name it, sorted by file;
		// Everywhere, the files whose bytes cannot be read, which may name any scene; Unreadable, every Unreadable world, in
		// file order. While any file is unreadable, no island's unresolved reference is fixable.
		struct IslandWorldMap
		{
			std::vector<IslandWorld> Worlds{};
			std::map<std::string, std::vector<size_t>, std::less<>> ByIsland{};
			std::vector<size_t> Everywhere{};
			std::vector<size_t> Unreadable{};
		};

		// One scene the validator checks: the addressed open scene (whose checks may fix it), another open scene or a scratch
		// copy of a file. Layers is the project's physics layer table (M11), null when the settings give none (the physics
		// checks are skipped then). Worlds are the worlds whose SubScene anchors name the scene (ADR 0079 decision 1 item 2),
		// sorted by file, empty when none does, which makes the scene an island: an entity reference it does not hold resolves
		// against them, and SCENE_NO_PRIMARY_CAMERA and AUDIO_NO_LISTENER are left to them. Unreadable are every unreadable
		// world of the validation, which keep an island's unresolved references from being fixed. Both point into the
		// validation's IslandWorldMap, which outlives every check.
		struct CheckedScene
		{
			const Scene* Target = nullptr;
			std::string File{};
			CheckedSceneKind Kind = CheckedSceneKind::File;
			const PhysicsLayerTable* Layers = nullptr;
			std::vector<const IslandWorld*> Worlds{};
			std::vector<const IslandWorld*> Unreadable{};

			[[nodiscard]] bool IsAddressed() const { return Kind == CheckedSceneKind::Addressed; }
			[[nodiscard]] bool IsIsland() const { return !Worlds.empty(); }
		};

		// Where an entity reference of a checked scene resolves (ADR 0079 decision 1 item 2).
		enum class ReferenceResolution : uint8_t
		{
			Resolved, // an entity of the scene, or of every known world that names it, at least one
			Partial,  // an entity of some of the known worlds that name the scene, not of all: dangling where the others place it
			Dangling  // an entity of neither the scene nor any known world that names it
		};

		// The hint of an ENTITY_DANGLING_REFERENCE, and whether project.validate {fix} clears the reference.
		struct DanglingAdvice
		{
			std::string Hint{};
			bool Fixable = false;
		};

		// The first part of the hint of a fixable problem in a scene that project.validate {fix} does not fix where it is
		// (Docs/Decisions/0031-m20-contract.md decision 16): another open scene is fixed by addressing it, since scene.open
		// refuses a path that is already open, and a scene file by opening it.
		static std::string MakeFixElsewhereHint(const CheckedScene& checked)
		{
			if (checked.Kind != CheckedSceneKind::OtherOpen)
				return "open the scene (scene.open) to fix it";
			const std::string scene = checked.File.empty() ? std::string("its id from scene.list") : std::format("\"{}\"", checked.File);
			return std::format("fix it with project.validate {{fix}} and the scene target {} (or scene.activate the scene first)", scene);
		}

		// The position of one EntityRef value inside a component, as diagnostics name it (ProjectValidator::MakeDiagnosticId):
		// its top-level field, and the subject that tells apart several problems in one field.
		struct EntityRefSite
		{
			std::string Field{};
			std::string MapKey{}; // the first map key above the value; empty when none
			bool InArray = false; // the value is an array element (or below one)
		};

		// The fix of a dangling entity reference in one script slot's Fields (CheckSceneScripts, FixScriptReferences).
		struct ScriptReferenceFix
		{
			size_t Slot = 0; // the slot of the entity's Script list whose Fields hold the reference
			AssetHandle Script{};
			uint64_t Version = 0;
			std::string Field{};
			std::optional<VariantValue> Stored{};
			VariantValue Effective{};
			std::vector<size_t> Indices{};
			Ref<const ScriptFieldSchemaSource> Schemas{};
		};

		// A diagnostic with the subject its id was made from, which fixes need (ProjectDiagnostic does not carry it), for an
		// asset scan diagnostic the registry's own diagnostic, which AssetRegistry::PlanFix identifies, and for
		// PHYSICS_ADJACENT_STATIC_BODIES the entity its fix gives a Static RigidBody (PhysicsDiagnostic::FixTarget).
		struct CollectedDiagnostic
		{
			ProjectDiagnostic Diagnostic{};
			std::string Subject{};
			std::optional<AssetDiagnostic> Scan{};
			UUID FixTarget{};
			std::optional<ScriptReferenceFix> ScriptReference{};
		};

		// What a validation found: the diagnostics, the scan of the Assets folder that their asset fixes are planned on, and the
		// worlds of the islands it checked (ADR 0079 decision 1 item 2), whose entities the fix never clears a reference to.
		struct Collection
		{
			std::vector<CollectedDiagnostic> Diagnostics{};
			std::optional<AssetRegistry> Scanned{};
			Scope<IslandWorldMap> IslandWorlds{}; // a Scope, so the checks' pointers into it survive the collection's moves
		};

		// What one validation's graph checks share (M24, Docs/Decisions/0035-m24-contract.md decision 5): the node library,
		// built at the first graph a check reads, and the graphs reported GRAPH_INVALID, whose import fails for that cause.
		struct GraphChecks
		{
			Scope<GraphNodeLibrary> Library{};
			std::set<AssetHandle> Invalid{};
		};

		// A Graph-imported source the graph checks read.
		struct GraphSource
		{
			VfsPath Path{};
			AssetHandle Handle{};
		};

		constexpr std::string_view GraphInvalidHint =
			"correct the graph at this node and pointer with the graph edit methods (graph.read lists the same findings); it does not import until it validates";
		constexpr std::string_view GraphUnreachableHint = "link the node into an event's flow with graph.connect, or remove it with graph.removeNodes";

	}

	namespace Utils {

		// The subject of a dangling reference (ADR 0008 decision 17): the map key in a map field, the dangling UUID in an array
		// field, nothing for a plain field.
		static std::string MakeReferenceSubject(const EntityRefSite& site, UUID id)
		{
			if (!site.MapKey.empty())
				return site.MapKey;
			return site.InArray ? id.ToString() : std::string();
		}

		// The 16 hex digits of a valid UUID, or "" for the invalid one (a diagnostic about no particular entity).
		static std::string FormatOptionalUUID(UUID id)
		{
			return id.IsValid() ? id.ToString() : std::string();
		}

		static CollectedDiagnostic MakeDiagnostic(std::string_view code, DiagnosticSeverity severity, std::string message, const DiagnosticSite& site,
			std::string hint, bool autoFixable)
		{
			CollectedDiagnostic collected;
			collected.Subject = site.Subject;
			ProjectDiagnostic& diagnostic = collected.Diagnostic;
			diagnostic.Id = ProjectValidator::MakeDiagnosticId(code, site.File, site.Entity, site.Component, site.Field, site.Subject);
			diagnostic.Severity = severity;
			diagnostic.Code = std::string(code);
			diagnostic.Message = std::move(message);
			diagnostic.Entity = site.Entity;
			diagnostic.Component = site.Component;
			diagnostic.Field = site.Field;
			diagnostic.File = site.File;
			diagnostic.Hint = std::move(hint);
			diagnostic.AutoFixable = autoFixable;
			return collected;
		}

		// The last segment of a JSON pointer, unescaped ("/Entities/3/Components/Rigid~1Body" -> "Rigid/Body").
		static std::string LastPointerSegment(std::string_view pointer)
		{
			const size_t slash = pointer.rfind('/');
			std::string segment(slash == std::string_view::npos ? pointer : pointer.substr(slash + 1));
			for (size_t found = segment.find("~1"); found != std::string::npos; found = segment.find("~1", found + 1))
				segment.replace(found, 2, "/");
			for (size_t found = segment.find("~0"); found != std::string::npos; found = segment.find("~0", found + 1))
				segment.replace(found, 2, "~");
			return segment;
		}

		// The first segment of a JSON pointer, unescaped ("/Mass/0" -> "Mass"); empty for the root.
		static std::string FirstPointerSegment(std::string_view pointer)
		{
			if (pointer.size() < 2 || pointer.front() != '/')
				return {};
			const size_t end = pointer.find('/', 1);
			return LastPointerSegment(pointer.substr(0, end));
		}

		// A load diagnostic's message without the loader's " (repaired: ...)" note: the validator's scratch load repairs
		// nothing on disk.
		static std::string StripRepairNote(const std::string& message)
		{
			const size_t note = message.find(RepairedSuffix);
			return note == std::string::npos ? message : message.substr(0, note);
		}

		// Calls `visit(site, id)` for every non-null EntityRef value inside `value` (a JSON value of `type`); when it returns
		// true, the value is replaced with null (the fix of ENTITY_DANGLING_REFERENCE). Variant values are skipped: their
		// schemas (script fields) are resolved by their own owners (M13).
		template<typename Visit>
		static void VisitEntityRefs(Json& value, const TypeInfo& type, const EntityRefSite& site, Visit& visit)
		{
			switch (type.GetKind())
			{
				case FieldType::EntityRef:
				{
					if (!value.is_string())
						return;
					const Result<std::string> text = JsonReader(value).ReadString();
					const std::optional<UUID> id = text.has_value() ? UUID::FromString(*text) : std::nullopt;
					if (id.has_value() && id->IsValid() && visit(site, *id))
						value = Json();
					return;
				}
				case FieldType::Array:
				{
					if (!value.is_array() || type.GetElement() == nullptr)
						return;
					EntityRefSite element = site;
					element.InArray = true;
					for (Json& item : value)
						VisitEntityRefs(item, *type.GetElement(), element, visit);
					return;
				}
				case FieldType::Map:
				{
					if (!value.is_object() || type.GetElement() == nullptr)
						return;
					for (auto member = value.begin(); member != value.end(); ++member)
					{
						EntityRefSite element = site;
						if (element.MapKey.empty())
							element.MapKey = member.key();
						VisitEntityRefs(member.value(), *type.GetElement(), element, visit);
					}
					return;
				}
				case FieldType::Struct:
				{
					if (!value.is_object() || type.GetStruct() == nullptr)
						return;
					for (const Scope<FieldInfo>& field : type.GetStruct()->GetFields())
					{
						if (field->IsVirtual() || !field->GetMeta().Serialized)
							continue;
						const auto member = value.find(field->GetName());
						if (member != value.end())
							VisitEntityRefs(member.value(), field->GetType(), site, visit);
					}
					return;
				}
				case FieldType::Bool:
				case FieldType::Int32:
				case FieldType::UInt32:
				case FieldType::Float:
				case FieldType::Vec2:
				case FieldType::Vec3:
				case FieldType::Vec4:
				case FieldType::Quat:
				case FieldType::Color3:
				case FieldType::Color4:
				case FieldType::Bool3:
				case FieldType::String:
				case FieldType::AssetRef:
				case FieldType::Enum:
				case FieldType::Variant:
					return;
			}
		}

		// Calls `visit(site, id)` for every EntityRef value in every top-level field of the component JSON `component`.
		template<typename Visit>
		static void VisitComponentEntityRefs(Json& component, const ComponentInfo& info, Visit& visit)
		{
			for (const Scope<FieldInfo>& field : info.GetFields())
			{
				if (field->IsVirtual() || !field->GetMeta().Serialized)
					continue;
				const auto member = component.find(field->GetName());
				if (member == component.end())
					continue;
				EntityRefSite site;
				site.Field = field->GetName();
				VisitEntityRefs(member.value(), field->GetType(), site, visit);
			}
		}

		// The components whose EntityRef fields name scene entities: stored, non-entity-level and maintained by the user.
		// Hidden components (Prefab, PrefabLink) refer to prefab-local ids and instance roots, which the structural checks
		// own (SCENE_INCONSISTENT_PREFAB_LINK).
		static bool HasSceneReferences(const ComponentInfo& info)
		{
			return info.HasFlag(ComponentFlags::Serializable) && !info.HasFlag(ComponentFlags::EntityLevel) && !info.HasFlag(ComponentFlags::Hidden)
				&& info.GetHostOps() != nullptr;
		}

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3E): whether `entity` is a camera the scene's
		// view can render through, a Camera without a CameraTarget (a target camera never renders the view). CheckCameras and the
		// Primary cameras' fixes both count these alone, so the two cannot disagree; RENDER_CAMERA_TARGET_INVALID reports a
		// Primary target camera, which neither touches.
		static bool IsViewCamera(ConstEntity entity)
		{
			return entity.HasComponent<CameraComponent>() && !entity.HasComponent<CameraTargetComponent>();
		}

		// The worlds of `worlds` that name the scene `file`, sorted by file, those that may name any scene included; none for a
		// scene never saved, which no anchor can name.
		static std::vector<const IslandWorld*> FindWorldsOf(const IslandWorldMap* worlds, std::string_view file)
		{
			std::vector<const IslandWorld*> found;
			if (worlds == nullptr || file.empty())
				return found;
			if (const auto named = worlds->ByIsland.find(file); named != worlds->ByIsland.end())
			{
				for (const size_t index : named->second)
					found.push_back(&worlds->Worlds[index]);
			}
			for (const size_t index : worlds->Everywhere)
			{
				if (std::ranges::find(found, &worlds->Worlds[index]) == found.end())
					found.push_back(&worlds->Worlds[index]);
			}
			std::ranges::stable_sort(found, {}, &IslandWorld::File);
			return found;
		}

		// Every unreadable world of `worlds`, in file order.
		static std::vector<const IslandWorld*> FindUnreadableWorlds(const IslandWorldMap* worlds)
		{
			std::vector<const IslandWorld*> found;
			if (worlds != nullptr)
			{
				for (const size_t index : worlds->Unreadable)
					found.push_back(&worlds->Worlds[index]);
			}
			return found;
		}

		// The worlds of `worlds` for which `select` holds.
		template<typename Select>
		static std::vector<const IslandWorld*> SelectWorlds(const std::vector<const IslandWorld*>& worlds, Select select)
		{
			std::vector<const IslandWorld*> selected;
			for (const IslandWorld* world : worlds)
			{
				if (select(*world))
					selected.push_back(world);
			}
			return selected;
		}

		// The worlds of an island's `worlds` (not empty) that lack what the island needs of them, by the one rule every need
		// follows, the references' (the p11s-validate recheck's R1): a need is met when at least one world that names the island
		// is known and every known world meets it (`meets`). A world that is not known (unreadable, or a prefab) neither meets
		// nor lacks it: it only keeps the fix off (AdviseDanglingReference), and an unreadable one is reported as
		// ASSET_IMPORT_FAILED (ReportUnreadableWorlds). So: the known worlds that do not meet it, or every world when none is
		// known (an island that only prefabs or unreadable files name keeps its reports, as does every scene that no anchor
		// names while a file's bytes cannot be read); empty when the need is met.
		template<typename Meets>
		static std::vector<const IslandWorld*> FindLackingWorlds(const std::vector<const IslandWorld*>& worlds, Meets meets)
		{
			const std::vector<const IslandWorld*> known = SelectWorlds(worlds, [](const IslandWorld& world)
			{
				return world.IsKnown();
			});
			if (known.empty())
				return worlds;
			return SelectWorlds(known, [&meets](const IslandWorld& world)
			{
				return !meets(world);
			});
		}

		// "'A'" or "'A', 'B'": how a message names `worlds`.
		static std::string JoinWorldNames(const std::vector<const IslandWorld*>& worlds)
		{
			std::string names;
			for (const IslandWorld* world : worlds)
				names += std::format("{}{}", names.empty() ? "" : ", ", world->Name);
			return names;
		}

		// What a message says of the worlds of `lacking`, which lack what an island needs of them (`what`: "it", "a primary
		// camera"): "'B' lacks it", the unreadable ones "'C' cannot be read", the prefabs "the prefab 'P' may place it in any
		// scene", each part after "; ".
		static std::string DescribeLackingWorlds(const std::vector<const IslandWorld*>& lacking, std::string_view what)
		{
			std::string text;
			const auto append = [&text](std::string part)
			{
				text += std::format("{}{}", text.empty() ? "" : "; ", part);
			};
			const std::vector<const IslandWorld*> known = SelectWorlds(lacking, [](const IslandWorld& world)
			{
				return world.IsKnown();
			});
			const std::vector<const IslandWorld*> unreadable = SelectWorlds(lacking, [](const IslandWorld& world)
			{
				return world.Kind == IslandWorldKind::Unreadable;
			});
			const std::vector<const IslandWorld*> prefabs = SelectWorlds(lacking, [](const IslandWorld& world)
			{
				return world.Kind == IslandWorldKind::Prefab;
			});
			if (!known.empty())
				append(std::format("{} lack{} {}", JoinWorldNames(known), known.size() == 1 ? "s" : "", what));
			if (!unreadable.empty())
				append(std::format("{} cannot be read", JoinWorldNames(unreadable)));
			if (!prefabs.empty())
				append(std::format("{} may place it in any scene", JoinWorldNames(prefabs)));
			return text;
		}

		// The hint's part for the unreadable worlds of `unreadable`: "correct '<file>', which cannot be read, then validate
		// again"; empty for none.
		static std::string AdviseUnreadableWorlds(const std::vector<const IslandWorld*>& unreadable)
		{
			if (unreadable.empty())
				return {};
			return std::format("correct {}, which cannot be read, then validate again", JoinWorldNames(unreadable));
		}

		// Whether a known world of `worlds` holds the entity `id`: a reference that project.validate {fix} never clears, since a
		// placement there resolves it.
		static bool IsWorldEntity(const std::vector<const IslandWorld*>& worlds, UUID id)
		{
			return std::ranges::any_of(worlds, [id](const IslandWorld* world)
			{
				return world->Entities.contains(id);
			});
		}

		// Where the entity reference `id` of `checked` resolves: in the scene, else, for an island, in the worlds that name it,
		// by FindLackingWorlds' rule (a placement keeps the island's references out of it, so one resolves in the world that
		// places the island): Resolved when every known world holds it, Partial when only some do, Dangling when none does. A
		// world whose entities are unknown neither holds nor lacks it: it only keeps the fix from clearing it
		// (AdviseDanglingReference).
		static ReferenceResolution ResolveEntityReference(const CheckedScene& checked, UUID id)
		{
			if (checked.Target->FindEntityByID(id).IsValid())
				return ReferenceResolution::Resolved;
			if (!checked.IsIsland())
				return ReferenceResolution::Dangling;
			const auto holds = [id](const IslandWorld& world)
			{
				return world.Entities.contains(id);
			};
			if (FindLackingWorlds(checked.Worlds, holds).empty())
				return ReferenceResolution::Resolved;
			return IsWorldEntity(checked.Worlds, id) ? ReferenceResolution::Partial : ReferenceResolution::Dangling;
		}

		// How an ENTITY_DANGLING_REFERENCE message names the target `id` of a reference that does not resolve: "<id>, which is
		// not an entity of the scene", and for an island what each world that names it says of the entity (those that hold it,
		// then DescribeLackingWorlds), and the unreadable files that keep the fix from clearing it.
		static std::string DescribeDanglingTarget(const CheckedScene& checked, UUID id)
		{
			std::string text = std::format("{}, which is not an entity of the scene", id.ToString());
			if (!checked.IsIsland())
				return text;
			const std::vector<const IslandWorld*> holding = SelectWorlds(checked.Worlds, [id](const IslandWorld& world)
			{
				return world.Entities.contains(id);
			});
			const std::vector<const IslandWorld*> lacking = SelectWorlds(checked.Worlds, [id](const IslandWorld& world)
			{
				return !world.Entities.contains(id);
			});
			text += "; of the worlds that name it, ";
			if (!holding.empty())
				text += std::format("{} hold{} it{}", JoinWorldNames(holding), holding.size() == 1 ? "s" : "", lacking.empty() ? "" : "; ");
			text += DescribeLackingWorlds(lacking, "it");
			const std::vector<const IslandWorld*> elsewhere = SelectWorlds(checked.Unreadable, [&checked](const IslandWorld& world)
			{
				return std::ranges::find(checked.Worlds, &world) == checked.Worlds.end();
			});
			if (!elsewhere.empty())
				text += std::format("; it is not fixed while {} cannot be read", JoinWorldNames(elsewhere));
			return text;
		}

		// The advice for a reference of `checked` that resolves as `resolution` (Dangling or Partial). The addressed scene's fix
		// clears one that no world holds, but never an island's while a world that names it is not known (unreadable, or a
		// prefab placed in any scene) or while any file is unreadable (the review's decision 1: an unreadable file never makes
		// an island read as unnamed): it is reported, the hint naming what to correct. One that a known world holds (Partial) is
		// never cleared, since that would break it there.
		static DanglingAdvice AdviseDanglingReference(const CheckedScene& checked, ReferenceResolution resolution, std::string_view what)
		{
			if (resolution == ReferenceResolution::Partial)
				return { "point it at an entity that every known world naming the scene holds, or stop naming the scene from the worlds that lack it", false };
			const bool unknownWorld = std::ranges::any_of(checked.Worlds, [](const IslandWorld* world)
			{
				return !world->IsKnown();
			});
			if (checked.IsIsland() && (unknownWorld || !checked.Unreadable.empty()))
			{
				const std::string correct = AdviseUnreadableWorlds(checked.Unreadable);
				if (!correct.empty())
					return { correct + ", or point it at an existing entity", false };
				return { "point it at an entity of the scene, or of every scene a prefab that names it is placed in: the fix leaves it, since those "
						 "scenes are not known",
					false };
			}
			if (checked.IsAddressed())
				return { std::format("fix it to clear {}, or point it at an existing entity", what), true };
			return { MakeFixElsewhereHint(checked) + ", or point it at an existing entity", false };
		}

		static void CheckCameras(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const Scene& scene = *checked.Target;
			std::vector<ConstEntity> cameras;
			std::vector<ConstEntity> primaries;
			scene.ForEachCanonical([&cameras, &primaries](ConstEntity entity)
			{
				if (!IsViewCamera(entity))
					return;
				cameras.push_back(entity);
				if (entity.GetComponent<CameraComponent>().Primary)
					primaries.push_back(entity);
			});

			DiagnosticSite site;
			site.File = checked.File;
			site.Component = "Camera";
			site.Field = "Primary";
			if (primaries.size() > 1)
			{
				std::string names;
				for (const ConstEntity primary : primaries)
					names += std::format("{}'{}'", names.empty() ? "" : ", ", scene.GetEntityPath(primary));
				std::string hint = checked.IsAddressed() ? std::string("fix it to keep only the first in scene order Primary, or clear Primary on all but one camera")
														 : MakeFixElsewhereHint(checked) + ", or clear Primary on all but one camera";
				diagnostics.push_back(MakeDiagnostic(SceneMultiplePrimaryCamerasCode, DiagnosticSeverity::Error,
					std::format("{} cameras are Primary ({}); a scene renders through one", primaries.size(), names), site, std::move(hint),
					checked.IsAddressed()));
				return;
			}
			if (!primaries.empty() || scene.GetEntityCount() == 0)
				return;
			// ADR 0079 decision 1 item 2: an island renders through the primary camera of the world that places it (a placement
			// demotes its own), so it needs none of its own when the worlds that name it have one, by FindLackingWorlds' rule:
			// every known world, and at least one. Otherwise the report names the worlds that lack one and is never fixable: the
			// island's own camera made Primary would be demoted again.
			if (checked.IsIsland())
			{
				const std::vector<const IslandWorld*> lacking = FindLackingWorlds(checked.Worlds, [](const IslandWorld& world)
				{
					return world.HasPrimaryCamera;
				});
				if (lacking.empty())
					return;
				const std::string own = cameras.empty() ? std::string("the scene has no camera")
														: std::format("none of the scene's {} camera(s) is Primary", cameras.size());
				const std::string correct = AdviseUnreadableWorlds(SelectWorlds(lacking, [](const IslandWorld& world)
				{
					return world.Kind == IslandWorldKind::Unreadable;
				}));
				diagnostics.push_back(MakeDiagnostic(SceneNoPrimaryCameraCode, DiagnosticSeverity::Warning,
					std::format("{}, and an island renders through the primary camera of the world that places it: of the worlds that name it, {}", own,
						DescribeLackingWorlds(lacking, "a primary camera")),
					site,
					std::format("give each world that names the island a primary camera (a placement demotes the island's own), or stop naming the "
								"island from it{}{}",
						correct.empty() ? "" : "; ", correct),
					false));
				return;
			}

			if (cameras.empty())
			{
				diagnostics.push_back(MakeDiagnostic(SceneNoPrimaryCameraCode, DiagnosticSeverity::Warning, "the scene has no camera", site,
					"add one with entity.create {components: {Camera: {Primary: true}}}", false));
				return;
			}
			const bool fixable = checked.IsAddressed() && cameras.size() == 1;
			std::string hint = fixable ? "fix it to make the scene's only camera Primary" : "set Primary on the camera the scene renders through";
			diagnostics.push_back(MakeDiagnostic(SceneNoPrimaryCameraCode, DiagnosticSeverity::Warning,
				std::format("none of the scene's {} camera(s) is Primary", cameras.size()), site, std::move(hint), fixable));
		}

		// RENDER_LIGHT_LIMIT_EXCEEDED (M8, §13.7; ProjectValidator.h): the validator cannot know every view, so it counts the
		// scene's effectively enabled lights against what one view shades, the project's Rendering.MaxShadedLights (M29).
		static void CheckLightLimit(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const uint32_t maxShadedLights = editor.GetProject().GetSettings().Rendering.MaxShadedLights;
			const Scene& scene = *checked.Target;
			size_t lights = 0;
			scene.ForEachCanonical([&lights](ConstEntity entity)
			{
				if (entity.HasComponent<HierarchyDisabledTag>())
					return;
				lights += static_cast<size_t>(entity.HasComponent<DirectionalLightComponent>()) + static_cast<size_t>(entity.HasComponent<PointLightComponent>())
					+ static_cast<size_t>(entity.HasComponent<SpotLightComponent>());
			});
			if (lights <= maxShadedLights)
				return;
			DiagnosticSite site;
			site.File = checked.File;
			diagnostics.push_back(MakeDiagnostic(RenderLightLimitExceededCode, DiagnosticSeverity::Warning,
				std::format("the scene has {} enabled lights; a view shades at most {} (Rendering.MaxShadedLights), and leaves out the least important "
							"lights it sees beyond that",
					lights, maxShadedLights),
				site, "raise Rendering.MaxShadedLights, disable or remove lights, or keep fewer of them in view at once", false));
		}

		// The audio checks of §13.7 (FindAudioSceneIssues): AUDIO_MULTIPLE_PRIMARY_LISTENERS on each extra primary listener
		// (fixable in the open scene: its Primary is cleared) and AUDIO_NO_LISTENER on the first spatial AudioSource, which an
		// island leaves out when the worlds that name it have a listener, by FindLackingWorlds' rule (ADR 0079 decision 1 item 2:
		// a placed island's sources are heard from the world's listener, or its primary camera, a placement demoting the
		// island's own), and otherwise reports naming the worlds that lack one.
		static void CheckAudio(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const std::vector<const IslandWorld*> unheard = FindLackingWorlds(checked.Worlds, [](const IslandWorld& world)
			{
				return world.HasListener;
			});
			for (AudioSceneIssue& issue : FindAudioSceneIssues(*checked.Target))
			{
				if (checked.IsIsland() && issue.Code == AudioNoListenerCode)
				{
					if (unheard.empty())
						continue;
					const std::string correct = AdviseUnreadableWorlds(SelectWorlds(unheard, [](const IslandWorld& world)
					{
						return world.Kind == IslandWorldKind::Unreadable;
					}));
					issue.Message += std::format("; an island is heard from the world that places it, and of the worlds that name it, {}",
						DescribeLackingWorlds(unheard, "a listener (an AudioListener or a primary camera)"));
					issue.Hint = std::format("give each world that names the island an AudioListener or a primary camera (a placement demotes the "
											 "island's own), or stop naming the island from it{}{}",
						correct.empty() ? "" : "; ", correct);
				}
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				const bool listener = issue.Code == AudioMultiplePrimaryListenersCode;
				site.Component = listener ? "AudioListener" : "AudioSource";
				site.Field = listener ? "Primary" : "";
				const bool fixable = issue.AutoFixable && checked.IsAddressed();
				std::string hint = issue.AutoFixable && !checked.IsAddressed() ? MakeFixElsewhereHint(checked) + ", or clear Primary on all but one AudioListener"
																			   : std::move(issue.Hint);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(hint), fixable));
			}

			// M72 (Scene/AudioOcclusionValidation.h, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3H):
			// AUDIO_PORTAL_ONE_ROOM and AUDIO_OCCLUDER_NO_COLLIDER, the occluders against the scene's bodies; neither is fixable.
			if (checked.Layers == nullptr)
				return;
			for (AudioOcclusionSceneIssue& issue : FindAudioOcclusionSceneIssues(*checked.Target, *checked.Layers))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = std::move(issue.Component);
				site.Field = std::move(issue.Field);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The sprite checks (M21, Scene/SpriteValidation.h): SPRITE_UNKNOWN_SORTING_LAYER against the project's
		// SortingLayers.Layers, and SPRITE_FRAME_OUT_OF_RANGE, SPRITE_UNKNOWN_CLIP and M33's PARTICLE_FRAME_OUT_OF_RANGE against
		// each sheet that loads; then M61's PARTICLE_SUBEMITTER_INVALID (Scene/ParticleWorldValidation.h, beside the particles'
		// other finding, so CheckScene gains no call); none is fixable.
		static void CheckSprites(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const std::vector<std::string>& layers = editor.GetProject().GetSettings().SortingLayers.Layers;
			for (SpriteSceneIssue& issue : FindSpriteSceneIssues(*checked.Target, editor.GetEngine().GetAssetManager(), layers))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = std::move(issue.Component);
				site.Field = std::move(issue.Field);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
			for (ParticleWorldSceneIssue& issue : FindParticleWorldIssues(*checked.Target))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = std::move(issue.Component);
				site.Field = std::move(issue.Field);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		static void CheckDanglingReferences(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const Scene& scene = *checked.Target;
			const TypeRegistry& registry = scene.GetTypeRegistry();
			scene.ForEachCanonical([&](ConstEntity entity)
			{
				for (const ComponentInfo* info : registry.GetComponents())
				{
					if (!HasSceneReferences(*info) || !info->GetHostOps()->Has(entity))
						continue;
					Result<Json> component = ComponentAccess::GetComponentJson(entity, info->GetName());
					if (!component)
						continue;
					const auto visit = [&](const EntityRefSite& site, UUID id)
					{
						const ReferenceResolution resolution = ResolveEntityReference(checked, id);
						if (resolution == ReferenceResolution::Resolved)
							return false;
						DiagnosticSite where;
						where.File = checked.File;
						where.Entity = entity.GetUUID().ToString();
						where.Component = info->GetName();
						where.Field = site.Field;
						where.Subject = MakeReferenceSubject(site, id);
						DanglingAdvice advice = AdviseDanglingReference(checked, resolution, "the reference");
						diagnostics.push_back(MakeDiagnostic(EntityDanglingReferenceCode, DiagnosticSeverity::Warning,
							std::format("'{}.{}' of '{}' refers to {}", info->GetName(), site.Field, scene.GetEntityPath(entity),
								DescribeDanglingTarget(checked, id)),
							where, std::move(advice.Hint), advice.Fixable));
						return false;
					};
					VisitComponentEntityRefs(*component, *info, visit);
				}
			});
		}

		// The COMPONENT_* code of a component a Repair load rejected (SCENE_INVALID_COMPONENT has no single validator code,
		// ADR 0006 decision 35): its own value fails the registry's checks (out of range), or it conflicts with or misses
		// another component of its entity.
		static void ClassifyInvalidComponent(const Scene& scratch, const LoadDiagnostic& diagnostic, const LoadRepair* repair,
			const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const TypeRegistry& registry = scratch.GetTypeRegistry();
			const std::string name = LastPointerSegment(diagnostic.JsonPointer);
			const ComponentInfo* info = registry.FindComponent(name);
			if (info == nullptr)
				return;

			DiagnosticSite site;
			site.File = checked.File;
			site.Entity = FormatOptionalUUID(diagnostic.Entity);
			site.Component = name;
			const std::string message = StripRepairNote(diagnostic.Message);

			if (repair != nullptr && !repair->Removed.IsNull())
			{
				ObjectPtr object = info->CreateDefault();
				const Status read = info->FromJson(object.get(), JsonReader(repair->Removed.Get()), ReadContext{});
				if (!read)
				{
					const std::vector<ErrorIssue>& issues = read.error().GetIssues();
					site.Field = issues.empty() ? FirstPointerSegment(read.error().GetLocation().JsonPointer.value_or(std::string()))
												: FirstPointerSegment(issues.front().JsonPointer);
					diagnostics.push_back(MakeDiagnostic(ComponentFieldOutOfRangeCode, DiagnosticSeverity::Error, message, site,
						std::string(ComponentHint), false));
					return;
				}
			}

			const ConstEntity entity = repair != nullptr ? scratch.FindEntityByID(repair->Entity) : ConstEntity();
			bool conflict = false;
			if (entity.IsValid())
			{
				for (const ComponentInfo* other : registry.GetComponents())
				{
					if (other == info || other->GetHostOps() == nullptr || !other->GetHostOps()->Has(entity))
						continue;
					const auto excludes = [](const ComponentInfo& component, const ComponentInfo* excluded)
					{
						return std::ranges::find(component.GetExcludes(), excluded) != component.GetExcludes().end();
					};
					conflict = conflict || excludes(*info, other) || excludes(*other, info);
				}
			}
			diagnostics.push_back(MakeDiagnostic(conflict ? ComponentConflictCode : ComponentMissingRequirementCode, DiagnosticSeverity::Error, message,
				site, std::string(ComponentHint), false));
		}

		// The validator diagnostics of a scene file's Repair load: structural codes through MapLoadCode, rejected components
		// through ClassifyInvalidComponent. The subject is the diagnostic's pointer within the file, which tells apart problems
		// of one code at one entity; files that are not open never change through a fix, so it is stable.
		static void MapLoadReport(const Scene& scratch, const LoadReport& report, const CheckedScene& checked,
			std::vector<CollectedDiagnostic>& diagnostics)
		{
			for (const LoadDiagnostic& diagnostic : report.Diagnostics)
			{
				if (diagnostic.Code == SceneInvalidComponentCode)
				{
					const auto repair = std::ranges::find_if(report.Repairs, [&diagnostic](const LoadRepair& candidate)
					{
						return candidate.Code == diagnostic.Code && candidate.JsonPointer == diagnostic.JsonPointer;
					});
					ClassifyInvalidComponent(scratch, diagnostic, repair != report.Repairs.end() ? &*repair : nullptr, checked, diagnostics);
					continue;
				}

				const std::string_view code = ProjectValidator::MapLoadCode(diagnostic.Code);
				if (code.empty())
					continue;
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(diagnostic.Entity);
				if (code == SceneDuplicateUniqueComponentCode)
					site.Component = LastPointerSegment(diagnostic.JsonPointer);
				site.Subject = diagnostic.JsonPointer;
				const DiagnosticSeverity severity = code == SceneNonCanonicalOrderCode ? DiagnosticSeverity::Warning : DiagnosticSeverity::Error;
				diagnostics.push_back(MakeDiagnostic(code, severity, StripRepairNote(diagnostic.Message), site, std::string(StructuralHint), false));
			}
		}

		// Calls `visit(site, handle, acceptedType)` for every non-null AssetRef value inside `value` (a JSON value of `type`).
		// Variant values are skipped like in VisitEntityRefs.
		template<typename Visit>
		static void VisitAssetRefs(const Json& value, const TypeInfo& type, const EntityRefSite& site, Visit& visit)
		{
			switch (type.GetKind())
			{
				case FieldType::AssetRef:
				{
					if (!value.is_string())
						return;
					const Result<std::string> text = JsonReader(value).ReadString();
					const std::optional<UUID> handle = text.has_value() ? UUID::FromString(*text) : std::nullopt;
					if (handle.has_value() && handle->IsValid())
						visit(site, *handle, std::string_view(type.GetAssetTypeName()));
					return;
				}
				case FieldType::Array:
				{
					if (!value.is_array() || type.GetElement() == nullptr)
						return;
					EntityRefSite element = site;
					element.InArray = true;
					for (const Json& item : value)
						VisitAssetRefs(item, *type.GetElement(), element, visit);
					return;
				}
				case FieldType::Map:
				{
					if (!value.is_object() || type.GetElement() == nullptr)
						return;
					for (auto member = value.begin(); member != value.end(); ++member)
					{
						EntityRefSite element = site;
						if (element.MapKey.empty())
							element.MapKey = member.key();
						VisitAssetRefs(member.value(), *type.GetElement(), element, visit);
					}
					return;
				}
				case FieldType::Struct:
				{
					if (!value.is_object() || type.GetStruct() == nullptr)
						return;
					for (const Scope<FieldInfo>& field : type.GetStruct()->GetFields())
					{
						if (field->IsVirtual() || !field->GetMeta().Serialized)
							continue;
						const auto member = value.find(field->GetName());
						if (member != value.end())
							VisitAssetRefs(member.value(), field->GetType(), site, visit);
					}
					return;
				}
				case FieldType::Bool:
				case FieldType::Int32:
				case FieldType::UInt32:
				case FieldType::Float:
				case FieldType::Vec2:
				case FieldType::Vec3:
				case FieldType::Vec4:
				case FieldType::Quat:
				case FieldType::Color3:
				case FieldType::Color4:
				case FieldType::Bool3:
				case FieldType::String:
				case FieldType::EntityRef:
				case FieldType::Enum:
				case FieldType::Variant:
					return;
			}
		}

		// Calls `visit(site, handle, acceptedType)` for every AssetRef value in the top-level fields `fields` of `object`.
		template<typename Visit>
		static void VisitFieldAssetRefs(const Json& object, std::span<const Scope<FieldInfo>> fields, Visit& visit)
		{
			for (const Scope<FieldInfo>& field : fields)
			{
				if (field->IsVirtual() || !field->GetMeta().Serialized)
					continue;
				const auto member = object.find(field->GetName());
				if (member == object.end())
					continue;
				EntityRefSite site;
				site.Field = field->GetName();
				VisitAssetRefs(member.value(), field->GetType(), site, visit);
			}
		}

		// ASSET_MISSING for a reference no registry knows, ASSET_TYPE_MISMATCH for one of another type than `acceptedType`
		// (empty: any type) or one that cannot be loaded at all (a dependency file). The manager knows the built-ins too.
		// `describe` names the referencing place for the message; it runs only when there is a diagnostic, because an entity
		// path costs a walk over the entity's same-named siblings.
		template<typename Describe>
		static void CheckAssetReference(const EditorContext& editor, AssetHandle handle, std::string_view acceptedType, const DiagnosticSite& site,
			const Describe& describe, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const EditorAssetManager& assets = editor.GetAssets();
			const AssetType actual = assets.GetAssetType(handle);
			const std::string expected = acceptedType.empty() ? std::string("asset") : std::string(acceptedType);
			CollectedDiagnostic collected;
			if (actual == AssetType::None && assets.GetMetadata(handle) == nullptr)
			{
				collected = MakeDiagnostic(AssetMissingCode, DiagnosticSeverity::Error,
					std::format("{} refers to the {} {}, which no asset has", describe(), expected, handle.ToString()), site,
					"restore the asset (edit.undo of its deletion, or from version control), or assign another one", false);
			}
			else if (actual == AssetType::None || (!acceptedType.empty() && AssetTypeToString(actual) != acceptedType))
			{
				const std::string what = actual == AssetType::None ? std::string("a dependency file, which is never loaded on its own")
																   : std::format("a {}", AssetTypeToString(actual));
				collected = MakeDiagnostic(AssetTypeMismatchCode, DiagnosticSeverity::Error,
					std::format("{} refers to {} ({}), but takes a {}", describe(), handle.ToString(), what, expected), site,
					std::format("assign an asset of type {}", expected), false);
			}
			else
			{
				return;
			}
			collected.Diagnostic.Asset = handle.ToString();
			diagnostics.push_back(std::move(collected));
		}

		// The asset references of one component (by its JSON), and of a prefab instance its prefab (PREFAB_MISSING_ASSET when
		// it is not registered: the scene still loads, fully expanded, §5.5). `owner` names the component's entity for messages,
		// called only when there is a diagnostic (an entity path walks the entity's same-named siblings, so computing it for
		// every component of a large scene would cost time quadratic in its entities).
		template<typename Owner>
		static void CheckComponentAssets(const EditorContext& editor, const ComponentInfo& info, const Json& component, const DiagnosticSite& at,
			const Owner& owner, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const TypeRegistry& registry = editor.GetTypeRegistry();
			if (&info == registry.FindComponent<PrefabInstanceComponent>())
			{
				const auto prefab = component.find("Prefab");
				const Result<std::string> text = prefab != component.end() && prefab->is_string() ? JsonReader(*prefab).ReadString()
																								  : Result<std::string>(std::string());
				const std::optional<UUID> handle = text.has_value() ? UUID::FromString(*text) : std::nullopt;
				if (!handle.has_value() || !handle->IsValid())
					return;
				DiagnosticSite site = at;
				site.Component = info.GetName();
				site.Field = "Prefab";
				if (editor.GetAssets().GetAssetType(*handle) == AssetType::None && editor.GetAssets().GetMetadata(*handle) == nullptr)
				{
					CollectedDiagnostic collected = MakeDiagnostic(PrefabMissingAssetCode, DiagnosticSeverity::Warning,
						std::format("'{}' is an instance of the prefab {}, which is not registered; it stays as it is, fully expanded", owner(),
							handle->ToString()),
						site, "restore the prefab asset, or unpack the instance (prefab.unpack)", false);
					collected.Diagnostic.Asset = handle->ToString();
					diagnostics.push_back(std::move(collected));
					return;
				}
				const auto describe = [&owner]()
				{
					return std::format("the instance '{}'", owner());
				};
				CheckAssetReference(editor, *handle, AssetTypeToString(AssetType::Prefab), site, describe, diagnostics);
				return;
			}

			const auto visit = [&](const EntityRefSite& reference, AssetHandle handle, std::string_view acceptedType)
			{
				DiagnosticSite site = at;
				site.Component = info.GetName();
				site.Field = reference.Field;
				site.Subject = MakeReferenceSubject(reference, handle);
				const auto describe = [&info, &reference, &owner]()
				{
					return std::format("'{}.{}' of '{}'", info.GetName(), reference.Field, owner());
				};
				CheckAssetReference(editor, handle, acceptedType, site, describe, diagnostics);
			};
			VisitFieldAssetRefs(component, info.GetFields(), visit);
		}

		// The components whose asset references the validator checks: those whose entity references it checks, plus the hidden
		// prefab instance component, whose prefab reference PREFAB_MISSING_ASSET covers.
		static bool HasAssetReferences(const ComponentInfo& info, const TypeRegistry& registry)
		{
			if (&info == registry.FindComponent<PrefabInstanceComponent>())
				return info.GetHostOps() != nullptr;
			return HasSceneReferences(info);
		}

		static void CheckSceneAssets(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const Scene& scene = *checked.Target;
			const TypeRegistry& registry = scene.GetTypeRegistry();
			scene.ForEachCanonical([&](ConstEntity entity)
			{
				for (const ComponentInfo* info : registry.GetComponents())
				{
					if (!HasAssetReferences(*info, registry) || !info->GetHostOps()->Has(entity))
						continue;
					const Result<Json> component = ComponentAccess::GetComponentJson(entity, info->GetName());
					if (!component)
						continue;
					DiagnosticSite site;
					site.File = checked.File;
					site.Entity = entity.GetUUID().ToString();
					const auto owner = [&scene, entity]()
					{
						return scene.GetEntityPath(entity);
					};
					CheckComponentAssets(editor, *info, *component, site, owner, diagnostics);
				}
			});
		}

		// The physics codes of the scene (M11, Scene/PhysicsValidation.h). Mesh colliders load their meshes, and (M21,
		// Docs/Decisions/0032-m21-contract.md decision 25) tilemap colliders their tilemaps, through the asset manager the editor
		// injects into its engine context (EditorContext::Create). Only the open scene's diagnostics are fixable: the fix edits
		// the open scene.
		static void CheckPhysics(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			if (checked.Layers == nullptr)
				return;
			// M21 (Docs/Decisions/0032-m21-contract.md decision 12): the 2D world's diagnostics follow the 3D world's. M36
			// (Docs/Decisions/0053-m36-contact-surfaces.md decision 6): the collider surfaces' follow both.
			std::vector<PhysicsDiagnostic> found = ValidateScenePhysics(*checked.Target, *checked.Layers, editor.GetEngine().GetAssetManager());
			std::vector<PhysicsDiagnostic> found2D = ValidateScenePhysics2D(*checked.Target, *checked.Layers, editor.GetEngine().GetAssetManager());
			found.insert(found.end(), std::make_move_iterator(found2D.begin()), std::make_move_iterator(found2D.end()));
			std::vector<PhysicsDiagnostic> surfaces = ValidateSceneSurfaces(*checked.Target, *checked.Layers);
			found.insert(found.end(), std::make_move_iterator(surfaces.begin()), std::make_move_iterator(surfaces.end()));
			// M37 (Scene/PhysicsJoints.h, Docs/Decisions/0054-m37-joints.md decision 9): PHYSICS_JOINT_INVALID, from the joint
			// composition over the scene's bodies, as the play session's PhysicsSystem raises it. The bodies are composed once, for
			// the joints and (M44) the vehicles.
			const PhysicsComposition bodies = ComposePhysicsBodies(*checked.Target, *checked.Layers);
			PhysicsJointComposition joints = ComposePhysicsJoints(*checked.Target, bodies);
			found.insert(found.end(), std::make_move_iterator(joints.Diagnostics.begin()), std::make_move_iterator(joints.Diagnostics.end()));
			// M44 (Scene/PhysicsMassValidation.h, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): PHYSICS_MASS_UNUSED.
			std::vector<PhysicsDiagnostic> masses = ValidateSceneMassProperties(*checked.Target, *checked.Layers);
			found.insert(found.end(), std::make_move_iterator(masses.begin()), std::make_move_iterator(masses.end()));
			// M44 (Scene/PhysicsVehicles.h): PHYSICS_VEHICLE_INVALID, from the vehicle composition over the scene's bodies, as the
			// play session's PhysicsSystem raises it.
			PhysicsVehicleComposition vehicles = ComposePhysicsVehicles(*checked.Target, bodies);
			found.insert(found.end(), std::make_move_iterator(vehicles.Diagnostics.begin()), std::make_move_iterator(vehicles.Diagnostics.end()));
			// M70 (Scene/PhysicsRopes.h, Docs/Decisions/0094-m70-ropes.md decision 3I): PHYSICS_ROPE_INVALID, from the rope composition
			// over the scene's bodies, as the play session's PhysicsSystem raises it.
			PhysicsRopeComposition ropes = ComposePhysicsRopes(*checked.Target, bodies);
			found.insert(found.end(), std::make_move_iterator(ropes.Diagnostics.begin()), std::make_move_iterator(ropes.Diagnostics.end()));
			// M70: and a Rope's undeclared CollisionLayer (PHYSICS_UNKNOWN_LAYER, as a Foliage's), as the session reports it in play.
			checked.Target->ForEachCanonical([&checked, &found](ConstEntity entity)
			{
				const RopeComponent* rope = entity.TryGetComponent<RopeComponent>();
				if (rope == nullptr || entity.HasComponent<HierarchyDisabledTag>() || checked.Layers->FindLayer(rope->CollisionLayer).has_value())
					return;
				found.push_back(PhysicsDiagnostic{ .Code = std::string(PhysicsUnknownLayerCode),
					.Severity = DiagnosticSeverity::Error,
					.Entity = entity.GetUUID(),
					.Component = "Rope",
					.Field = "CollisionLayer",
					.Message = std::format("the Rope of '{}' names the layer '{}', which the project's physics settings do not declare; its cable uses layer '{}'",
						entity.GetName(), rope->CollisionLayer, DefaultPhysicsLayerName),
					.Hint = "declare the layer in Physics.Layers with project.setSettings, or name a declared layer" });
			});
			for (const PhysicsDiagnostic& physics : found)
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(physics.Entity);
				site.Component = physics.Component;
				site.Field = physics.Field;
				site.Subject = physics.Subject;
				CollectedDiagnostic collected =
					MakeDiagnostic(physics.Code, physics.Severity, physics.Message, site, physics.Hint, physics.AutoFixable && checked.IsAddressed());
				collected.FixTarget = physics.FixTarget;
				diagnostics.push_back(std::move(collected));
			}
		}

		// The animation checks of §13.7 (M23, Scene/AnimationValidation.h): ANIMATION_NO_ANIMATOR and ANIMATION_SKELETON_MISMATCH
		// on each SkinnedMesh they name, its mesh and skeleton loaded through the editor's asset manager, then M41's
		// ANIMATION_ATTACHMENT_INVALID on each BoneAttachment it names (Scene/BoneAttachments.h), then M57's ANIMATION_IK_INVALID
		// on each AnimatorIk it names, against the project's physics layers (Scene/AnimatorIk.h). None is fixable.
		static void CheckAnimation(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			std::vector<AnimationSceneIssue> issues = FindAnimationSceneIssues(*checked.Target, *assets);
			std::vector<AnimationSceneIssue> attachments = FindBoneAttachmentIssues(*checked.Target, *assets);
			issues.insert(issues.end(), std::make_move_iterator(attachments.begin()), std::make_move_iterator(attachments.end()));
			std::vector<AnimationSceneIssue> solving = FindAnimatorIkIssues(*checked.Target, *assets, checked.Layers);
			issues.insert(issues.end(), std::make_move_iterator(solving.begin()), std::make_move_iterator(solving.end()));
			for (AnimationSceneIssue& issue : issues)
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The probe checks of §13.7 (M26, Scene/ProbeValidation.h): PROBE_NOT_BAKED on each IrradianceVolume and ReflectionProbe
		// without data that loads through the editor's asset manager, and M45's PROBE_NOT_RELIGHTABLE on each a Sky does not
		// relight. Not fixable: baking renders (lighting.bake).
		static void CheckProbes(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			for (ProbeSceneIssue& issue : FindProbeSceneIssues(*checked.Target, *assets))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The navigation checks of §13.7 (M30, Scene/NavigationValidation.h): NAV_MESH_NOT_BAKED and NAV_MESH_STALE on the scene's
		// Navigation component, its mesh loaded and its bake input recomputed through the editor's asset manager. Neither is
		// fixable: baking writes files (navigation.bake). M62's NAV_AGENT_INVALID checks an island's agents against the worlds
		// that name it (ADR 0079 decision 1 item 2), by the one rule every need of an island follows (FindLackingWorlds): a need
		// is met when at least one world that names the island is known and every known one meets it.
		static void CheckNavigation(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			NavAgentWorldCheck islandWorlds;
			if (checked.IsIsland())
			{
				islandWorlds = [&checked](NavAgentWorldNeed need, std::string_view agentType) -> std::optional<std::string>
				{
					const std::vector<const IslandWorld*> lacking = FindLackingWorlds(checked.Worlds, [need, agentType](const IslandWorld& world)
					{
						if (!world.NavAgentTypes.has_value())
							return false;
						return need == NavAgentWorldNeed::Navigation || std::ranges::find(*world.NavAgentTypes, agentType) != world.NavAgentTypes->end();
					});
					if (lacking.empty())
						return std::nullopt;
					return DescribeLackingWorlds(lacking, need == NavAgentWorldNeed::Navigation ? "a Navigation component" : "the agent type");
				};
			}
			for (NavigationSceneIssue& issue : FindNavigationSceneIssues(*checked.Target, *assets, checked.Layers, islandWorlds))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The terrain checks of §13.7 (M26, Scene/TerrainValidation.h): TERRAIN_NO_HEIGHTFIELD and TERRAIN_SPLAT_NOT_RAW on each
		// Terrain they name, its heightfield loaded and its splat map's .meta read through the editor's asset manager. Neither is
		// fixable.
		static void CheckTerrain(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			for (TerrainSceneIssue& issue : FindTerrainSceneIssues(*checked.Target, *assets))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The planar reflection checks of §13.7 (M42, Scene/PlanarReflectionValidation.h): RENDER_REFLECTION_INVALID on each
		// PlanarReflection it names, its mesh loaded through the editor's asset manager. Not fixable.
		static void CheckPlanarReflections(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			for (PlanarReflectionSceneIssue& issue : FindPlanarReflectionIssues(*checked.Target, *assets))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The static scenery checks of §13.7 (M43, Scene/StaticScenery.h): SCENE_STATIC_MOVES on each static entity that a
		// component moves every tick. Not fixable.
		static void CheckStaticScenery(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			for (StaticSceneryIssue& issue : FindStaticSceneryIssues(*checked.Target))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The sky checks of §13.7 (M45, Scene/SkyValidation.h): SKY_LIGHT_INVALID on a Sky whose Sun or Moon names no usable
		// light and SKY_ENVIRONMENT_IGNORED on each Environment beside a Sky. Not fixable.
		static void CheckSky(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			for (SkySceneIssue& issue : FindSkyIssues(*checked.Target))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The water checks of §13.7 (M47, Scene/WaterValidation.h): WATER_INVALID, WATER_WAVES_TOO_STEEP and
		// PHYSICS_BUOYANCY_INVALID on each Water or Buoyancy they name, the bodies composed with the project's layers when they
		// load. Not fixable. An island's Buoyancy.Water that the island does not hold resolves against the worlds that name it,
		// by the references' rule, which every need of an island follows (FindLackingWorlds; the p11s-validate review's
		// follow-up 1 and its recheck's R1): valid when at least one world that names the island is known and every known one
		// holds it as a Water, a world that is not known neither holding nor lacking it, and otherwise reported naming the
		// worlds that lack it.
		static void CheckWater(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			// Whether a world holds `water` as a Water: what an island's Buoyancy.Water needs of it.
			const auto holdsWater = [](UUID water)
			{
				return [water](const IslandWorld& world)
				{
					return world.Waters.contains(water);
				};
			};
			const auto isWorldWater = [&checked, &holdsWater](UUID water)
			{
				return checked.IsIsland() && FindLackingWorlds(checked.Worlds, holdsWater(water)).empty();
			};
			for (WaterSceneIssue& issue : FindWaterIssues(*checked.Target, checked.Layers, isWorldWater))
			{
				const ConstEntity owner = checked.IsIsland() && issue.Code == PhysicsBuoyancyInvalidCode && issue.Field == "Water"
					? checked.Target->FindEntityByID(issue.Entity)
					: ConstEntity();
				const BuoyancyComponent* buoyancy = owner.IsValid() ? owner.TryGetComponent<BuoyancyComponent>() : nullptr;
				if (buoyancy != nullptr && !checked.Target->FindEntityByID(buoyancy->Water).IsValid())
				{
					const std::vector<const IslandWorld*> lacking = FindLackingWorlds(checked.Worlds, holdsWater(buoyancy->Water));
					issue.Message += std::format("; of the worlds that name the island, {}", DescribeLackingWorlds(lacking, "it as a Water"));
				}
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// A scratch copy of the scene file `path` in Repair mode, as the checks read a file that no tab holds, its ids from `ids`
		// (which outlives it). Errors: the load's, when the file cannot be loaded (the file's own check reports that).
		static Result<Scope<Scene>> LoadScratchScene(const EditorContext& editor, const VfsPath& path, UUIDGenerator& ids)
		{
			SceneSpecification specification;
			specification.Name = std::string(path.GetStem());
			specification.Registry = &editor.GetTypeRegistry();
			specification.IdGenerator = &ids;
			Scope<Scene> scratch = Scene::Create(specification);
			LoadOptions options;
			options.Mode = LoadMode::Repair;
			options.RepairIdGenerator = &ids;
			options.SourcePath = std::string(path.GetPath());
			LoadReport report;
			ENGINE_TRY(SceneSerializer::LoadFromFile(*scratch, editor.GetVfs(), path, options, report));
			return scratch;
		}

		// The island `handle` as the checks read it: the open scene holding its file (its unsaved edits included), the checked scene
		// itself when it names itself, else a scratch copy of its file in Repair mode (`scratch` keeps it); null when it names no
		// scene file (ASSET_MISSING reports that) or the file cannot be loaded (the island's own check reports that).
		static const Scene* FindSubSceneIsland(const EditorContext& editor, const CheckedScene& checked, const std::string& path, UUIDGenerator& ids,
			Scope<Scene>& scratch)
		{
			if (path == checked.File)
				return checked.Target;
			if (editor.HasScene() && editor.GetScenePath().has_value() && std::string(editor.GetScenePath()->GetPath()) == path)
				return &editor.GetScene();
			for (const Utils::OpenSceneState& open : Utils::ListOpenScenes(editor))
			{
				if (open.Path.has_value() && std::string(open.Path->GetPath()) == path)
				{
					if (const Scene* scene = editor.FindScene(open.Id))
						return scene;
				}
			}
			const Result<VfsPath> file = VfsPath::Create("project", path);
			if (!file)
				return nullptr;
			Result<Scope<Scene>> loaded = LoadScratchScene(editor, *file, ids);
			if (!loaded)
				return nullptr;
			scratch = std::move(*loaded);
			return scratch.get();
		}

		// The sub-scene checks of §13.7 (M50, Scene/SubSceneValidation.h): SUBSCENE_INVALID on each anchor of the scene, then the
		// pass over the islands its anchors name (each once, in canonical order of their first anchor): SUBSCENE_NESTED and
		// SUBSCENE_SETTINGS_IGNORED on the island's entities, in the island's file, their subject the naming scene's file (so two
		// worlds naming one island report it for each). Not fixable.
		static void CheckSubScenes(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const auto push = [&diagnostics](SubSceneIssue& issue, std::string file, std::string subject)
			{
				DiagnosticSite site;
				site.File = std::move(file);
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				site.Subject = std::move(subject);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			};
			for (SubSceneIssue& issue : FindSubSceneIssues(*checked.Target))
				push(issue, checked.File, {});

			const AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			std::vector<AssetHandle> islands;
			checked.Target->ForEachCanonical([&islands](ConstEntity entity)
			{
				const SubSceneComponent* subScene = entity.TryGetComponent<SubSceneComponent>();
				if (subScene != nullptr && subScene->Scene.IsValid() && std::ranges::find(islands, subScene->Scene.GetHandle()) == islands.end())
					islands.push_back(subScene->Scene.GetHandle());
			});
			for (const AssetHandle island : islands)
			{
				if (assets->GetAssetType(island) != AssetType::Scene)
					continue;
				const std::string path = assets->GetReferencePath(island);
				UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0);
				Scope<Scene> scratch;
				const Scene* scene = FindSubSceneIsland(editor, checked, path, ids, scratch);
				if (scene == nullptr)
					continue;
				for (SubSceneIssue& issue : FindSubSceneIslandIssues(*scene, checked.File))
					push(issue, path, checked.File);
			}
		}

		// The foliage checks of §13.7 (M49, Scene/FoliageValidation.h): FOLIAGE_INVALID and FOLIAGE_OFF_TERRAIN on each Foliage
		// they name, its instances and its terrain's heightfield loaded through the editor's asset manager. Neither is fixable.
		static void CheckFoliage(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			for (FoliageSceneIssue& issue : FindFoliageIssues(*checked.Target, *assets))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = issue.Component;
				site.Field = issue.Field;
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
			// The foliage bodies' run-time refusals at edit time, with their codes (PhysicsValidation.h's promise that edit time
			// and run time agree; the W49.2 CPU review's finding 4): a colliding Foliage's undeclared CollisionLayer and the
			// colliders CheckFoliageColliders refuses (DescribeFoliageColliders' rules, building no geometry), as
			// PhysicsSystemFoliage.cpp's MakeFoliageBodies reports them in play.
			checked.Target->ForEachCanonical([&checked, assets, &diagnostics](ConstEntity entity)
			{
				const FoliageComponent* foliage = entity.TryGetComponent<FoliageComponent>();
				if (foliage == nullptr || entity.HasComponent<HierarchyDisabledTag>() || !foliage->Instances.IsValid() || !HasFoliageColliders(*foliage))
					return;
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(entity.GetUUID());
				site.Component = "Foliage";
				if (checked.Layers != nullptr && !checked.Layers->FindLayer(foliage->CollisionLayer).has_value())
				{
					site.Field = "CollisionLayer";
					diagnostics.push_back(MakeDiagnostic(PhysicsUnknownLayerCode, DiagnosticSeverity::Error,
						std::format("the Foliage of '{}' names the layer '{}', which the project's physics settings do not declare; its bodies use layer '{}'",
							entity.GetName(), foliage->CollisionLayer, DefaultPhysicsLayerName),
						site, "declare the layer in Physics.Layers with project.setSettings, or name a declared layer", false));
				}
				const AssetHandle handle = foliage->Instances.GetHandle();
				if (assets->GetAssetType(handle) != AssetType::Foliage)
					return;
				const Result<AssetRef<Asset>> loaded = assets->Load(handle);
				const AssetRef<FoliageData> instances = loaded.has_value() ? AssetCast<FoliageData>(*loaded) : nullptr;
				if (instances == nullptr)
					return;
				const Status colliders = CheckFoliageColliders(entity, *instances, *assets);
				if (!colliders)
				{
					site.Field = "Instances";
					diagnostics.push_back(MakeDiagnostic(PhysicsInvalidShapeCode, DiagnosticSeverity::Error,
						std::format("the foliage bodies of '{}' cannot be made: {}", entity.GetName(), colliders.error().GetMessageText()), site,
						"give the colliding layers colliders of at least 2 mm at the instances' scales, or Snap or replace the instances that are too small; a Mesh "
						"layer's model must be 2 mm to 100 km across at scale 1, where play builds its shape: use another model, or a Capsule or Box collider",
						false));
				}
			});
		}

		// The camera target and render layer checks of §13.7 (M52, Scene/CameraTargetValidation.h): RENDER_CAMERA_TARGET_INVALID
		// and RENDER_LAYER_UNKNOWN against the project's RenderLayers.Layers. Not fixable.
		static void CheckCameraTargets(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const std::vector<std::string>& layers = editor.GetProject().GetSettings().RenderLayers.Layers;
			for (CameraTargetSceneIssue& issue : FindCameraTargetIssues(*checked.Target, layers))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = std::move(issue.Component);
				site.Field = std::move(issue.Field);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The UI mask check of §13.7 (M58, Scene/UiMaskValidation.h): UI_MASK_INVALID. Not fixable.
		static void CheckUiMasks(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			for (UiMaskSceneIssue& issue : FindUiMaskIssues(*checked.Target))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = std::move(issue.Component);
				site.Field = std::move(issue.Field);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The camera lens check of §13.7 (M60, Scene/CameraLensValidation.h): RENDER_CAMERA_LENS_IGNORED. Not fixable.
		static void CheckCameraLenses(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			for (CameraLensSceneIssue& issue : FindCameraLensIssues(*checked.Target))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = std::move(issue.Component);
				site.Field = std::move(issue.Field);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		// The decal check of §13.7 (M59, Scene/DecalValidation.h): RENDER_DECAL_INVALID. Not fixable.
		static void CheckDecals(const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			for (DecalSceneIssue& issue : FindDecalIssues(*checked.Target))
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = FormatOptionalUUID(issue.Entity);
				site.Component = std::move(issue.Component);
				site.Field = std::move(issue.Field);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), site, std::move(issue.Hint), false));
			}
		}

		static Status CheckRenderScene(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			// M52 (the W52.1 review's finding 2): with the project's render layers, the list the scene's views extract with.
			const auto render = EvaluateRenderSceneValidation(*checked.Target, *editor.GetEngine().GetAssetManager(), editor.GetProject().GetSettings().RenderLayers.Layers);
			if (!render)
				return std::unexpected(Error(render.error()).WithContext(std::format("validating rendering in scene '{}'", checked.File)));
			DiagnosticSite site;
			site.File = checked.File;
			if (render->NoLighting)
				diagnostics.push_back(MakeDiagnostic(RenderNoLightingCode, DiagnosticSeverity::Warning,
					"the scene has nonemissive meshes but no contributing light or ambient illumination", site,
					"add a light or increase the environment's effective illumination", false));
			if (render->ShadowedSpotLights > MaxSpotShadowLights)
				diagnostics.push_back(MakeDiagnostic(RenderSpotShadowBudgetCode, DiagnosticSeverity::Warning,
					std::format("the scene has {} shadow-casting spot lights; each view shadows at most {}", render->ShadowedSpotLights, MaxSpotShadowLights),
					site, "disable shadows on less important spot lights or keep fewer in view at once", false));
			if (render->ShadowedPointLights > MaxPointShadowLights)
				diagnostics.push_back(MakeDiagnostic(RenderPointShadowBudgetCode, DiagnosticSeverity::Warning,
					std::format("the scene has {} shadow-casting point lights; each view shadows at most {}", render->ShadowedPointLights, MaxPointShadowLights),
					site, "disable shadows on less important point lights or keep fewer in view at once", false));
			// M64 (Scene/VolumetricFogValidation.h, Docs/Decisions/0086-m64-volumetric-light.md decision 3H):
			// RENDER_VOLUMETRIC_FOG_EMPTY, beside the other rendering findings, so CheckScene gains no call. Not fixable.
			for (VolumetricFogSceneIssue& issue : FindVolumetricFogIssues(*checked.Target))
			{
				DiagnosticSite volumeSite;
				volumeSite.File = checked.File;
				volumeSite.Entity = FormatOptionalUUID(issue.Entity);
				volumeSite.Component = std::move(issue.Component);
				volumeSite.Field = std::move(issue.Field);
				diagnostics.push_back(MakeDiagnostic(issue.Code, issue.Severity, std::move(issue.Message), volumeSite, std::move(issue.Hint), false));
			}
			return {};
		}

		// The resolved descriptor carries the element's AssetFilter at every array depth. Never infer references from
		// UUID-shaped strings or unknown overrides. Indices identify individual occurrences, including repeated handles.
		template<typename Visit>
		static void VisitScriptReferences(const Json& value, const FieldInfo& field, std::vector<size_t>& indices, Visit& visit)
		{
			if (field.GetKind() == FieldType::Array)
			{
				const FieldInfo* element = field.GetType().GetElementSchema();
				if (!value.is_array() || element == nullptr)
					return;
				for (size_t index = 0; index < value.size(); ++index)
				{
					indices.push_back(index);
					VisitScriptReferences(value[index], *element, indices, visit);
					indices.pop_back();
				}
				return;
			}
			if ((field.GetKind() != FieldType::EntityRef && field.GetKind() != FieldType::AssetRef) || !value.is_string())
				return;
			const auto id = JsonReader(value).ReadUUID();
			if (id && id->IsValid())
				visit(field, *id, indices);
		}

		// How a diagnostic's field names slot `slot` of a Script component's list: "Scripts[<slot>]", followed by ".Script"
		// or ".Fields.<name>" (Docs/Decisions/0031-m20-contract.md decision 17).
		static std::string MakeScriptSlotSiteField(size_t slot)
		{
			return std::format("Scripts[{}]", slot);
		}

		static Status CheckSceneScripts(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const EditorScriptService* service = editor.GetScriptService();
			if (service == nullptr)
				return {};
			// Every slot of each Script component, checked against its own script (Docs/Decisions/0031-m20-contract.md
			// decision 17); diagnostics name the slot in their field ("Scripts[1].Fields.Torque").
			struct InstanceSnapshot
			{
				UUID Entity{};
				std::string Path{};
				size_t Slot = 0;
				ScriptSlot Component{};
			};
			struct SchemaSnapshot
			{
				AssetRef<ScriptData> Script{};
				Ref<const ScriptFieldSchemaSource> Schemas{};
				uint64_t Version = 0;
			};
			// Loading may drain asset publications. Copy scene values before loading, and pin one immutable schema per
			// handle for the whole pass; fixes retain that same schema rather than resolving a later asset generation.
			std::vector<InstanceSnapshot> instances;
			checked.Target->ForEachCanonical([&checked, &instances](ConstEntity entity)
			{
				if (!entity.HasComponent<ScriptComponent>())
					return;
				const std::vector<ScriptSlot>& slots = entity.GetComponent<ScriptComponent>().Scripts;
				for (size_t slot = 0; slot < slots.size(); ++slot)
					instances.push_back({ entity.GetUUID(), checked.Target->GetEntityPath(entity), slot, slots[slot] });
			});
			std::map<AssetHandle, std::optional<SchemaSnapshot>> snapshots;
			for (const InstanceSnapshot& instance : instances)
			{
				const ScriptSlot& component = instance.Component;
				const AssetHandle handle = component.Script.GetHandle();
				if (!handle.IsValid() || editor.GetAssets().GetAssetType(handle) != AssetType::Script)
					continue; // The ordinary asset reference validator reports missing or mistyped handles.
				auto [snapshot, inserted] = snapshots.try_emplace(handle);
				if (inserted)
				{
					const auto loaded = service->GetFields(handle);
					if (loaded)
					{
						ENGINE_TRY_ASSIGN(auto schemas, ScriptFieldSchemaSource::Create({ { handle, *loaded } }));
						snapshot->second = SchemaSnapshot{ *loaded, std::move(schemas), editor.GetAssets().GetVersion(handle) };
					}
				}
				if (!snapshot->second)
					continue; // Source diagnostics below report compilation/import failures once per source.
				const SchemaSnapshot& schema = *snapshot->second;
				const std::string slotField = MakeScriptSlotSiteField(instance.Slot);
				DiagnosticSite site{ .File = checked.File, .Entity = instance.Entity.ToString(), .Component = "Script", .Field = slotField + ".Script" };
				if (schema.Script->Kind != ScriptKind::Behaviour)
				{
					auto diagnostic = MakeDiagnostic(ScriptNotBehaviourCode, DiagnosticSeverity::Error, "Script requires a Behaviour asset", site,
						"assign a script that returns Script.Define", false);
					diagnostic.Diagnostic.Asset = handle.ToString();
					diagnostics.push_back(std::move(diagnostic));
					continue;
				}
				std::map<std::string, VariantValue> effective;
				for (const ScriptFieldSchema& declaration : schema.Script->Fields)
					effective.emplace(declaration.Name, declaration.DefaultValue);
				for (const auto& [name, value] : component.Fields)
				{
					site.Field = slotField + ".Fields." + name;
					site.Subject = name;
					const auto descriptor = schema.Schemas->FindField(handle, name);
					if (!descriptor)
					{
						diagnostics.push_back(MakeDiagnostic(ScriptUnknownOverrideCode, DiagnosticSeverity::Error,
							std::format("script declares no field '{}'; the override is preserved", name), site,
							"remove or rename the override to a declared field", false));
						continue;
					}
					ValidationContext validation;
					(*descriptor)->ValidateJson(JsonReader(value.Get()), {}, validation);
					if (!validation.HasErrors())
						effective[name] = value;
					for (const auto& issue : validation.GetIssues())
					{
						site.Subject = name + issue.JsonPointer;
						diagnostics.push_back(MakeDiagnostic(ScriptFieldMismatchCode, DiagnosticSeverity::Error,
							std::format("{}{}: {}; the declared default is used", name, issue.JsonPointer, issue.Message), site,
							"correct the override to match its declared type and constraints", false));
					}
				}
				for (const auto& [name, value] : effective)
				{
					ENGINE_TRY_ASSIGN(const FieldInfo* descriptor, schema.Schemas->FindField(handle, name));
					const auto visit = [&](const FieldInfo& reference, UUID target, const std::vector<size_t>& indices)
					{
						DiagnosticSite where = site;
						where.Field = slotField + ".Fields." + name;
						for (const size_t index : indices)
							where.Field += std::format("[{}]", index);
						where.Subject = target.ToString();
						const std::string owner = std::format("'Script.{}' of '{}'", where.Field, instance.Path);
						if (reference.GetKind() == FieldType::AssetRef)
						{
							const auto describe = [&owner]()
							{
								return owner;
							};
							CheckAssetReference(editor, target, reference.GetMeta().AssetFilter, where, describe, diagnostics);
							return;
						}
						const ReferenceResolution resolution = ResolveEntityReference(checked, target);
						if (resolution == ReferenceResolution::Resolved)
							return;
						DanglingAdvice advice = AdviseDanglingReference(checked, resolution, "this reference override");
						auto diagnostic = MakeDiagnostic(EntityDanglingReferenceCode, DiagnosticSeverity::Warning,
							std::format("{} refers to {}", owner, DescribeDanglingTarget(checked, target)), where, std::move(advice.Hint), advice.Fixable);
						const auto stored = component.Fields.find(name);
						diagnostic.ScriptReference = ScriptReferenceFix{ .Slot = instance.Slot, .Script = handle, .Version = schema.Version, .Field = name, .Stored = stored == component.Fields.end() ? std::nullopt : std::optional(stored->second), .Effective = value, .Indices = indices, .Schemas = schema.Schemas };
						diagnostics.push_back(std::move(diagnostic));
					};
					std::vector<size_t> indices;
					VisitScriptReferences(value.Get(), *descriptor, indices, visit);
				}
			}
			return {};
		}

		// Whether an ancestor of `entity` holds a UiCanvas (a canvas's elements are the UiRects below it, UiLayout.h). Bounded by
		// the entity count, so a scratch scene's parent chain always ends.
		static bool HasUiCanvasAncestor(const Scene& scene, ConstEntity entity)
		{
			ConstEntity ancestor = entity.GetParent();
			for (size_t steps = 0; ancestor.IsValid() && steps < scene.GetEntityCount(); ++steps)
			{
				if (ancestor.HasComponent<UiCanvasComponent>())
					return true;
				ancestor = ancestor.GetParent();
			}
			return false;
		}

		// Whether `part` is a UI element below `widget` in the widget's canvas, the only part a widget's layout rule applies to
		// (Scene/UiLayout.h, C22.2 decision 26): it has a UiRect, and `widget` is an ancestor with no UiCanvas between them (a
		// canvas there starts a tree of its own). Bounded by the entity count, so a scratch scene's parent chain always ends.
		static bool IsUiWidgetPart(const Scene& scene, ConstEntity widget, ConstEntity part)
		{
			if (!part.HasComponent<UiRectComponent>())
				return false;
			ConstEntity ancestor = part.GetParent();
			for (size_t steps = 0; ancestor.IsValid() && steps < scene.GetEntityCount(); ++steps)
			{
				if (ancestor.GetUUID() == widget.GetUUID())
					return true;
				if (ancestor.HasComponent<UiCanvasComponent>())
					return false;
				ancestor = ancestor.GetParent();
			}
			return false;
		}

		// The UI checks (M22, Docs/Decisions/0033-m22-contract.md decisions 13 and 35), in canonical order:
		// UI_ELEMENT_WITHOUT_CANVAS on every entity with a UiRect and no UiCanvas on an ancestor, which layout leaves out
		// (Scene/UiLayout.h); UI_WIDGET_PART_INVALID on every UiToggle Graphic, UiSlider Fill or Handle, UiScrollView Content and
		// UiTextInput TextElement or Placeholder (C22.3, decision 53) that names an entity of the scene that is not a UI element
		// below its widget in its canvas, which the widget ignores (a null part is no part, and one the scene lacks is
		// ENTITY_DANGLING_REFERENCE's); and UI_IMAGE_FRAME_OUT_OF_RANGE on every UiImage whose Frame is not an index of its
		// sheet's Frames, which the Ui pass skips (Renderer/UiPass.h). A null sheet draws a plain rectangle and has no frames to
		// check; a sheet that is missing or fails to load is ASSET_MISSING's or ASSET_IMPORT_FAILED's. None is fixable: only
		// the author knows where an element, a part or a frame belongs.
		static void CheckUi(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const Scene& scene = *checked.Target;
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			scene.ForEachCanonical([&](ConstEntity entity)
			{
				DiagnosticSite site;
				site.File = checked.File;
				site.Entity = entity.GetUUID().ToString();
				if (entity.HasComponent<UiRectComponent>() && !HasUiCanvasAncestor(scene, entity))
				{
					site.Component = "UiRect";
					diagnostics.push_back(MakeDiagnostic(UiElementWithoutCanvasCode, DiagnosticSeverity::Warning,
						std::format("'{}' has a UiRect but no UiCanvas on an ancestor, so it is never laid out or drawn", scene.GetEntityPath(entity)),
						site, "move it below an entity with a UiCanvas (entity.reparent), or add a UiCanvas to its root", false));
				}
				const auto checkPart = [&scene, &entity, &site, &diagnostics](std::string_view component, std::string_view field, UUID part)
				{
					const ConstEntity target = part.IsValid() ? scene.FindEntityByID(part) : ConstEntity();
					if (!target.IsValid() || IsUiWidgetPart(scene, entity, target))
						return;
					DiagnosticSite partSite = site;
					partSite.Component = component;
					partSite.Field = field;
					diagnostics.push_back(MakeDiagnostic(UiWidgetPartInvalidCode, DiagnosticSeverity::Warning,
						std::format("{}.{} of '{}' names '{}', which is not a UI element below it in its canvas, so the widget ignores it",
							component, field, scene.GetEntityPath(entity), scene.GetEntityPath(target)),
						partSite,
						"name a UI element below the widget (an entity with a UiRect, with no UiCanvas in between), or clear the reference", false));
				};
				if (const UiToggleComponent* toggle = entity.TryGetComponent<UiToggleComponent>())
					checkPart("UiToggle", "Graphic", toggle->Graphic);
				if (const UiSliderComponent* slider = entity.TryGetComponent<UiSliderComponent>())
				{
					checkPart("UiSlider", "Fill", slider->Fill);
					checkPart("UiSlider", "Handle", slider->Handle);
				}
				if (const UiScrollViewComponent* scrollView = entity.TryGetComponent<UiScrollViewComponent>())
					checkPart("UiScrollView", "Content", scrollView->Content);
				if (const UiTextInputComponent* textInput = entity.TryGetComponent<UiTextInputComponent>())
				{
					checkPart("UiTextInput", "TextElement", textInput->TextElement);
					checkPart("UiTextInput", "Placeholder", textInput->Placeholder);
				}
				const UiImageComponent* image = entity.TryGetComponent<UiImageComponent>();
				if (image == nullptr || !image->Sheet.IsValid() || assets == nullptr)
					return;
				const Result<AssetRef<Asset>> loaded = assets->Load(image->Sheet.GetHandle());
				const AssetRef<SpriteSheetData> sheet = loaded ? AssetCast<SpriteSheetData>(*loaded) : AssetRef<SpriteSheetData>();
				if (!sheet || image->Frame < sheet->Frames.size())
					return;
				site.Component = "UiImage";
				site.Field = "Frame";
				diagnostics.push_back(MakeDiagnostic(UiImageFrameOutOfRangeCode, DiagnosticSeverity::Warning,
					std::format("'{}' draws frame {} of '{}', which has {} frame(s), so it draws nothing", scene.GetEntityPath(entity), image->Frame,
						assets->GetReferencePath(image->Sheet.GetHandle()), sheet->Frames.size()),
					site, "set UiImage.Frame below the sheet's frame count, or add the frame to the sheet (asset.setProperties)", false));
			});
		}

		static Status CheckScene(const EditorContext& editor, const CheckedScene& checked, std::vector<CollectedDiagnostic>& diagnostics)
		{
			CheckCameras(checked, diagnostics);
			CheckAudio(checked, diagnostics);
			CheckDanglingReferences(checked, diagnostics);
			CheckSceneAssets(editor, checked, diagnostics);
			ENGINE_TRY(CheckSceneScripts(editor, checked, diagnostics));
			CheckPhysics(editor, checked, diagnostics);
			CheckAnimation(editor, checked, diagnostics);
			CheckProbes(editor, checked, diagnostics);
			CheckLightLimit(editor, checked, diagnostics);
			CheckSprites(editor, checked, diagnostics);
			CheckUi(editor, checked, diagnostics);
			CheckTerrain(editor, checked, diagnostics);
			CheckNavigation(editor, checked, diagnostics);
			CheckPlanarReflections(editor, checked, diagnostics);
			CheckStaticScenery(checked, diagnostics);
			// M45 (ADR 0060's phase-8 ledger: after M43's CheckStaticScenery).
			CheckSky(checked, diagnostics);
			// M47 (phase 8's ledger: after M43's CheckStaticScenery and M45's CheckSky).
			CheckWater(checked, diagnostics);
			// M50 (phase 9's ledger: after M47's CheckWater, the first of the phase's checks).
			CheckSubScenes(editor, checked, diagnostics);
			// M49 (phase 9's ledger: after M47's CheckWater and M50's CheckSubScenes).
			CheckFoliage(editor, checked, diagnostics);
			// M52 (ADR 0060's phase-9 ledger: after CheckWater and the earlier phase 9 landers' checks).
			CheckCameraTargets(editor, checked, diagnostics);
			// M58 (phase 10's ledger: after CheckCameraTargets, the phase's only new call).
			CheckUiMasks(checked, diagnostics);
			// M60 (phase 11's ledger: after CheckUiMasks, the first of the phase's two new calls).
			CheckCameraLenses(checked, diagnostics);
			// M59 (phase 11's ledger: after CheckUiMasks and M60's CheckCameraLenses).
			CheckDecals(checked, diagnostics);
			return CheckRenderScene(editor, checked, diagnostics);
		}

		// Loads the scene file `path` into a scratch scene in Repair mode and checks it; a file that cannot be loaded at all is
		// ASSET_IMPORT_FAILED. `layers` as CheckedScene::Layers, `islandWorlds` the worlds of every island (CheckedScene::Worlds and
		// Unreadable).
		static Status CheckSceneFile(const EditorContext& editor, const VfsPath& path, const PhysicsLayerTable* layers, const IslandWorldMap* islandWorlds,
			std::vector<CollectedDiagnostic>& diagnostics)
		{
			UUIDGenerator scratchIds = UUIDGenerator::CreateDeterministic(0);
			SceneSpecification specification;
			specification.Name = std::string(path.GetStem());
			specification.Registry = &editor.GetTypeRegistry();
			specification.IdGenerator = &scratchIds;
			const Scope<Scene> scratch = Scene::Create(specification);

			LoadOptions options;
			options.Mode = LoadMode::Repair;
			options.RepairIdGenerator = &scratchIds;
			options.SourcePath = std::string(path.GetPath());
			LoadReport report;
			CheckedScene checked{ scratch.get(), std::string(path.GetPath()), CheckedSceneKind::File, layers, FindWorldsOf(islandWorlds, path.GetPath()),
				FindUnreadableWorlds(islandWorlds) };
			const Status loaded = SceneSerializer::LoadFromFile(*scratch, editor.GetVfs(), path, options, report);
			if (!loaded)
			{
				DiagnosticSite site;
				site.File = checked.File;
				diagnostics.push_back(MakeDiagnostic(AssetImportFailedCode, DiagnosticSeverity::Error,
					std::format("the scene file cannot be loaded: {}", loaded.error().ToString()), site,
					"correct the file by hand or restore it from version control; scene.open reports where loading fails", false));
				return {};
			}
			MapLoadReport(*scratch, report, checked, diagnostics);
			return CheckScene(editor, checked, diagnostics);
		}

		// The project file's name, relative to the project root ("Tetris.eproj").
		static std::string GetProjectFileName(const EditorContext& editor)
		{
			return FileSystem::PathToUtf8(editor.GetProject().GetProjectFile().filename());
		}

		// Whether the project-relative `path` names an existing file (an invalid path names none).
		static bool ProjectFileExists(const EditorContext& editor, std::string_view path)
		{
			const Result<VfsPath> file = VfsPath::Create("project", path);
			if (!file)
				return false;
			const Result<FileInfo> info = editor.GetVfs().GetInfo(*file);
			return info.has_value() && !info->IsDirectory;
		}

		// The registered main asset of the project-relative `path`, or null (an invalid path names none).
		static const AssetRecord* FindRegisteredAsset(const EditorContext& editor, std::string_view path)
		{
			const Result<VfsPath> file = VfsPath::Create("project", path);
			const AssetRecord* record = file ? editor.GetAssets().GetRegistry().FindBySourcePath(*file) : nullptr;
			return record != nullptr && record->Metadata.Kind == AssetMetaKind::Asset ? record : nullptr;
		}

		// TEST_SUITE_INVALID (ProjectValidator::CheckTestSuites, the rule Validate and testing exports share; M13, tightened in
		// M15 by Docs/Decisions/0024-m15-contract.md decision 6): per Testing.Suites entry, in entry order, a Script that is not
		// a registered TestSuite script, then a non-empty Scene that is not a registered Scene asset (a testing export packages
		// the scene, so a file the registry does not know is not enough).
		static void CheckTestSuiteSettings(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const ProjectSettings& settings = editor.GetProject().GetSettings();
			DiagnosticSite site;
			site.File = GetProjectFileName(editor);
			for (size_t index = 0; index < settings.Testing.Suites.size(); ++index)
			{
				const TestSuiteSettings& suite = settings.Testing.Suites[index];
				site.Field = std::format("Testing.Suites[{}]", index);
				site.Subject = std::to_string(index);
				const AssetRecord* script = FindRegisteredAsset(editor, suite.Script);
				bool validScript = false;
				if (script != nullptr && script->Metadata.Type == AssetType::Script && editor.GetScriptService() != nullptr)
				{
					const auto fields = editor.GetScriptService()->GetFields(script->Metadata.Handle);
					validScript = fields && (*fields)->Kind == ScriptKind::TestSuite;
				}
				if (!validScript)
				{
					diagnostics.push_back(MakeDiagnostic(TestSuiteInvalidCode, DiagnosticSeverity::Error,
						std::format("{} does not name a valid TestSuite script: '{}'", site.Field, suite.Script), site,
						"assign a script that returns Test.Suite", false));
				}
				if (suite.Scene.empty())
					continue;
				const AssetRecord* scene = FindRegisteredAsset(editor, suite.Scene);
				if (scene == nullptr || scene->Metadata.Type != AssetType::Scene)
				{
					site.Subject += "/Scene";
					diagnostics.push_back(MakeDiagnostic(TestSuiteInvalidCode, DiagnosticSeverity::Error,
						std::format("{} names '{}', which is not a registered scene", site.Field, suite.Scene), site,
						"create the scene (scene.new) or use an empty Scene for an empty test scene", false));
				}
			}
		}

		// The field of a diagnostic about the problem at `pointer`, an issue pointer of ValidateInputActions
		// ("/Input/Actions/<Name>/<Field>[/<i>]"): "Input.Actions.<Name>.<Field>[<i>]", the settings' own field form.
		static std::string MakeInputActionField(std::string_view pointer)
		{
			std::vector<std::string> segments;
			size_t start = 1;
			while (start <= pointer.size())
			{
				const size_t slash = pointer.find('/', start);
				const size_t end = slash == std::string_view::npos ? pointer.size() : slash;
				std::string segment(pointer.substr(start, end - start));
				for (size_t found = segment.find("~1"); found != std::string::npos; found = segment.find("~1", found + 1))
					segment.replace(found, 2, "/");
				for (size_t found = segment.find("~0"); found != std::string::npos; found = segment.find("~0", found + 1))
					segment.replace(found, 2, "~");
				segments.push_back(std::move(segment));
				start = end + 1;
			}
			std::string field;
			for (size_t index = 0; index < segments.size(); ++index)
			{
				const bool isIndex = index == 4 && !segments[index].empty() && std::ranges::all_of(segments[index], [](char character)
				{
					return character >= '0' && character <= '9';
				});
				field += isIndex ? std::format("[{}]", segments[index]) : std::format("{}{}", index == 0 ? "" : ".", segments[index]);
			}
			return field;
		}

		// INPUT_INVALID_ACTION (M34, Docs/Decisions/0049-m34-characters-input.md decision 7): one Error per problem that
		// play.start's check of Input.Actions finds (Session/PlayInput.h ValidateInputActions), in its order, on the project
		// file at the problem's field.
		static void CheckInputActions(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const Status valid = ValidateInputActions(editor.GetProject().GetSettings().Input);
			if (valid)
				return;
			DiagnosticSite site;
			site.File = GetProjectFileName(editor);
			for (const ErrorIssue& issue : valid.error().GetIssues())
			{
				site.Field = MakeInputActionField(issue.JsonPointer);
				site.Subject = issue.JsonPointer;
				std::string hint = issue.Hint.empty() ? std::string("correct the action with project.setSettings") : issue.Hint;
				diagnostics.push_back(MakeDiagnostic(InputInvalidActionCode, DiagnosticSeverity::Error,
					std::format("{}: {}", site.Field, issue.Message), site, std::move(hint), false));
			}
		}

		static void CheckSettings(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const ProjectSettings& settings = editor.GetProject().GetSettings();
			DiagnosticSite site;
			site.File = GetProjectFileName(editor);

			if (!settings.StartScene.empty() && !ProjectFileExists(editor, settings.StartScene))
			{
				site.Field = "StartScene";
				diagnostics.push_back(MakeDiagnostic(BuildStartSceneMissingCode, DiagnosticSeverity::Error,
					std::format("StartScene '{}' names no scene file", settings.StartScene), site,
					std::format("create it with scene.new {{path: \"{}\"}}, or set StartScene to an existing scene with project.setSettings",
						settings.StartScene),
					false));
			}

			site.Field = "Export.BuildScenes";
			std::set<std::string> reported;
			for (const std::string& scene : settings.Export.BuildScenes)
			{
				if (ProjectFileExists(editor, scene) || !reported.insert(scene).second)
					continue;
				site.Subject = scene;
				diagnostics.push_back(MakeDiagnostic(BuildSceneMissingCode, DiagnosticSeverity::Error,
					std::format("Export.BuildScenes names '{}', which is not a scene file", scene), site,
					"fix it to remove the entry, or create the scene with scene.new", true));
			}
			CheckTestSuiteSettings(editor, diagnostics);
			CheckInputActions(editor, diagnostics);

			// M72 (Scene/AudioOcclusionValidation.h, decision 3H): AUDIO_OCCLUSION_UNKNOWN_LAYER on each name of
			// Audio.Occlusion.Layers, then each key of its LayerMaterials, that Physics.Layers does not declare.
			const AudioOcclusionSettings& occlusion = settings.Audio.Occlusion;
			std::vector<std::string> materialNames;
			for (const auto& [name, material] : occlusion.LayerMaterials)
				materialNames.push_back(name);
			for (const AudioOcclusionLayerIssue& issue : FindAudioOcclusionUnknownLayers(settings.Physics.Layers, occlusion.Layers, materialNames))
			{
				site.Field = issue.Field;
				site.Subject = issue.Pointer;
				diagnostics.push_back(MakeDiagnostic(AudioOcclusionUnknownLayerCode, DiagnosticSeverity::Warning,
					std::format("{} names the physics layer '{}', which Physics.Layers does not declare; the occlusion ignores it", site.Field, issue.Name),
					site, "correct the name, or declare the layer in Physics.Layers, with project.setSettings", false));
			}
		}

		// Every file under project://Assets whose extension is one of `extensions`, sorted by path. Errors: the VFS errors other
		// than a missing Assets/ directory.
		static Result<std::vector<VfsPath>> ListAssetFiles(const EditorContext& editor, std::initializer_list<std::string_view> extensions)
		{
			ENGINE_TRY_ASSIGN(const VfsPath assets, VfsPath::Create("project", "Assets"));
			const Result<std::vector<VfsEntry>> entries = editor.GetVfs().List(assets, true);
			if (!entries)
			{
				if (entries.error().GetCode() == ErrorCode::NotFound)
					return std::vector<VfsPath>();
				return std::unexpected(Error(entries.error()).WithContext("while listing the project's asset files"));
			}
			std::vector<VfsPath> files;
			for (const VfsEntry& entry : *entries)
			{
				if (!entry.Info.IsDirectory && std::ranges::find(extensions, entry.Path.GetExtension()) != extensions.end())
					files.push_back(entry.Path);
			}
			std::ranges::sort(files, {}, &VfsPath::GetPath);
			return files;
		}

		// Every .scene file under project://Assets, sorted by path (ListAssetFiles).
		static Result<std::vector<VfsPath>> ListSceneFiles(const EditorContext& editor)
		{
			return ListAssetFiles(editor, { ".scene" });
		}

		// M62: the agent types of the Navigation component `scene`'s bake reads (the first, in canonical order, on an effectively
		// enabled entity), or nullopt without one (IslandWorld::NavAgentTypes).
		static std::optional<std::vector<std::string>> FindNavAgentTypes(const Scene& scene)
		{
			if (scene.GetRegistry().view<NavigationComponent>().empty())
				return std::nullopt;
			std::optional<std::vector<std::string>> names;
			scene.ForEachCanonical([&names](ConstEntity entity)
			{
				if (names.has_value() || !entity.IsActive() || !entity.HasComponent<NavigationComponent>())
					return;
				names.emplace();
				for (const NavAgentType& type : entity.GetComponent<NavigationComponent>().AgentTypes)
					names->push_back(type.Name);
			});
			return names;
		}

		// The scene assets the SubScene anchors of `scene` name, in canonical order (repeats kept).
		static std::vector<AssetHandle> FindAnchorScenes(const Scene& scene)
		{
			std::vector<AssetHandle> handles;
			scene.ForEachCanonical([&handles](ConstEntity entity)
			{
				const SubSceneComponent* subScene = entity.TryGetComponent<SubSceneComponent>();
				if (subScene != nullptr && subScene->Scene.IsValid())
					handles.push_back(subScene->Scene.GetHandle());
			});
			return handles;
		}

		// The handles a text that does not parse may hold: each run of exactly 16 hex digits, either case, as UUID::FromString
		// reads an asset handle, in text order.
		static std::vector<AssetHandle> FindHandlesInText(std::string_view text)
		{
			std::vector<AssetHandle> handles;
			const auto isHex = [](char character)
			{
				return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') || (character >= 'A' && character <= 'F');
			};
			size_t index = 0;
			while (index < text.size())
			{
				if (!isHex(text[index]))
				{
					++index;
					continue;
				}
				const size_t start = index;
				while (index < text.size() && isHex(text[index]))
					++index;
				if (index - start != 16)
					continue;
				const std::optional<UUID> handle = UUID::FromString(text.substr(start, 16));
				if (handle.has_value() && handle->IsValid())
					handles.emplace_back(*handle);
			}
			return handles;
		}

		// The worlds that name each island (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 2, with the
		// p11s-validate review's decisions), read as the validation reads every scene: each open scene's in-memory state, then
		// each other scene file and each prefab file under Assets/. Built afresh by each validation and never kept, so it
		// follows every edit and every file written since the last one; each world is kept once, whatever the number of
		// islands it names.
		//   - A file is read as text, and one whose text holds no "SubScene" (the anchor's component key, which the serializer
		//     always writes) is skipped unparsed: it holds no anchor (the review's finding 5).
		//   - A file whose bytes cannot be read may name any scene (Everywhere). One that does not parse may name each scene
		//     whose handle its text holds (FindHandlesInText). A scene file whose document names scenes but does not load names
		//     those. Each is an Unreadable world: while any is, no island's unresolved reference is fixable, and each reference
		//     and camera or listener report names it.
		//   - A prefab whose document names scenes is a Prefab world of each (the review's follow-up 2): a session may place the
		//     anchor in any scene, so its world's entities, camera and listener are not known.
		//   - A scene file that loads is a Scene world of the islands its loaded copy's anchors name, as the checks read it.
		// A scene naming itself is not its own world (SUBSCENE_NESTED reports it), and a handle that is not a scene asset names
		// no island (ASSET_MISSING or ASSET_TYPE_MISMATCH reports it). Errors: those of ListAssetFiles.
		static Result<Scope<IslandWorldMap>> FindIslandWorlds(const EditorContext& editor)
		{
			Scope<IslandWorldMap> map = CreateScope<IslandWorldMap>();
			const AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return map;
			// The islands `handles` name from the world `file`: scene assets other than itself, each once.
			const auto findIslands = [assets](const std::vector<AssetHandle>& handles, std::string_view file)
			{
				std::vector<std::string> paths;
				for (const AssetHandle handle : handles)
				{
					if (assets->GetAssetType(handle) != AssetType::Scene)
						continue;
					std::string path = assets->GetReferencePath(handle);
					if (path != file && std::ranges::find(paths, path) == paths.end())
						paths.push_back(std::move(path));
				}
				return paths;
			};
			// Records `world` as a world of each island of `paths`, and of every scene with `everywhere`.
			const auto addWorld = [&map](IslandWorld world, const std::vector<std::string>& paths, bool everywhere)
			{
				const size_t index = map->Worlds.size();
				if (world.Kind == IslandWorldKind::Unreadable)
					map->Unreadable.push_back(index);
				if (everywhere)
					map->Everywhere.push_back(index);
				for (const std::string& path : paths)
					map->ByIsland[path].push_back(index);
				map->Worlds.push_back(std::move(world));
			};
			// A Scene world of `scene`: its entities, waters, camera and listener.
			const auto describeScene = [](const Scene& scene, std::string file, std::string name)
			{
				IslandWorld world{ .File = std::move(file), .Name = std::move(name), .Kind = IslandWorldKind::Scene };
				scene.ForEachCanonical([&world](ConstEntity entity)
				{
					world.Entities.insert(entity.GetUUID());
					if (entity.HasComponent<WaterComponent>())
						world.Waters.insert(entity.GetUUID());
				});
				world.HasPrimaryCamera = FindPrimaryCamera(scene).IsValid();
				world.HasListener = SelectAudioListener(scene).Source != AudioListenerSource::None;
				world.NavAgentTypes = FindNavAgentTypes(scene);
				return world;
			};

			std::vector<VfsPath> inMemory;
			for (const Utils::OpenSceneState& open : Utils::ListOpenScenes(editor))
			{
				const Scene* scene = open.Addressed && editor.HasScene() ? &editor.GetScene() : editor.FindScene(open.Id);
				if (scene == nullptr)
					continue;
				if (open.Path.has_value())
					inMemory.push_back(*open.Path);
				const std::string file = open.Path.has_value() ? std::string(open.Path->GetPath()) : std::string();
				const std::vector<std::string> paths = findIslands(FindAnchorScenes(*scene), file);
				if (!paths.empty())
					addWorld(describeScene(*scene, file, file.empty() ? Utils::NameOpenScene(open) : std::format("'{}'", file)), paths, false);
			}

			ENGINE_TRY_ASSIGN(const std::vector<VfsPath> files, ListAssetFiles(editor, { ".scene", ".prefab" }));
			for (const VfsPath& path : files)
			{
				if (std::ranges::find(inMemory, path) != inMemory.end())
					continue;
				const std::string file(path.GetPath());
				const bool prefab = path.GetExtension() == ".prefab";
				const std::string name = prefab ? std::format("the prefab '{}'", file) : std::format("'{}'", file);
				const auto addUnreadable = [&addWorld, &file, &name](std::string error, const std::vector<std::string>& paths, bool everywhere)
				{
					addWorld(IslandWorld{ .File = file, .Name = name, .Kind = IslandWorldKind::Unreadable, .Error = std::move(error) }, paths, everywhere);
				};
				const Result<std::string> text = editor.GetVfs().ReadText(path);
				if (!text)
				{
					addUnreadable(text.error().ToString(), {}, true);
					continue;
				}
				if (!text->contains("\"SubScene\""))
					continue;
				const Result<Json> document = JsonReader::Parse(*text);
				if (!document)
				{
					addUnreadable(document.error().ToString(), findIslands(FindHandlesInText(*text), file), false);
					continue;
				}
				const std::vector<std::string> paths = findIslands(FindSubSceneAssets(*document), file);
				if (paths.empty())
					continue;
				if (prefab)
				{
					addWorld(IslandWorld{ .File = file, .Name = name, .Kind = IslandWorldKind::Prefab }, paths, false);
					continue;
				}
				UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0);
				Result<Scope<Scene>> scratch = LoadScratchScene(editor, path, ids);
				if (!scratch)
				{
					addUnreadable(scratch.error().ToString(), paths, false);
					continue;
				}
				// The loaded copy's anchors decide, as the checks read the file.
				const std::vector<std::string> loaded = findIslands(FindAnchorScenes(**scratch), file);
				if (!loaded.empty())
					addWorld(describeScene(**scratch, file, name), loaded, false);
			}
			for (auto& entry : map->ByIsland)
			{
				std::ranges::stable_sort(entry.second, {}, [&map](size_t index)
				{
					return std::string_view(map->Worlds[index].File);
				});
			}
			return map;
		}

		// The ASSET_IMPORT_FAILED of each unreadable world of `worlds` that `diagnostics` does not report yet (the project scope's
		// CheckSceneFile reports a scene file that does not load, and the import diagnostics a prefab), so the file that keeps an
		// island's references from being fixed is reported in its own right (the review's decision 1).
		static void ReportUnreadableWorlds(const std::vector<const IslandWorld*>& unreadable, std::vector<CollectedDiagnostic>& diagnostics)
		{
			for (const IslandWorld* world : unreadable)
			{
				const bool reported = std::ranges::any_of(diagnostics, [world](const CollectedDiagnostic& collected)
				{
					return collected.Diagnostic.Code == AssetImportFailedCode && collected.Diagnostic.File == world->File;
				});
				if (reported)
					continue;
				DiagnosticSite site;
				site.File = world->File;
				diagnostics.push_back(MakeDiagnostic(AssetImportFailedCode, DiagnosticSeverity::Error,
					std::format("the file cannot be loaded: {}", world->Error), site,
					"correct the file by hand or restore it from version control: until it loads, no island's unresolved entity reference is fixed, "
					"since the file may name the island from a SubScene anchor",
					false));
			}
		}

		// The validator's own scan of the Assets folder (a copy of the editor's registry, so the keeper rule sees the registered
		// paths, scanned now: the report describes the files as they are), its diagnostics under their codes. nullopt without
		// an Assets folder.
		static Result<std::optional<AssetRegistry>> ScanAssets(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			ENGINE_TRY_ASSIGN(const VfsPath assets, VfsPath::Create("project", "Assets"));
			if (!editor.GetVfs().Exists(assets))
				return std::optional<AssetRegistry>();
			ImporterRegistry importers;
			RegisterBuiltinImporters(importers);
			AssetRegistry scanned = editor.GetAssets().GetRegistry();
			ENGINE_TRY_ASSIGN(const AssetScanResult scan, scanned.Scan(editor.GetVfs(), assets, importers.Describe()));
			for (const AssetDiagnostic& diagnostic : scan.Diagnostics)
			{
				DiagnosticSite site;
				site.File = diagnostic.Path;
				site.Subject = diagnostic.Subject;
				CollectedDiagnostic collected = MakeDiagnostic(diagnostic.Code, diagnostic.Severity, diagnostic.Message, site, diagnostic.Hint,
					diagnostic.AutoFixable);
				collected.Diagnostic.Asset = FormatOptionalUUID(diagnostic.Asset);
				collected.Scan = diagnostic;
				diagnostics.push_back(std::move(collected));
			}
			return std::optional<AssetRegistry>(std::move(scanned));
		}

		// The import diagnostics the asset manager holds: failed imports and the importers' warnings (§7.4). The failed import of
		// a graph in `invalidGraphs`, which the graph checks reported GRAPH_INVALID, is that code's (M24,
		// Docs/Decisions/0035-m24-contract.md decision 5), never a second ASSET_IMPORT_FAILED.
		static void CollectImportDiagnostics(const EditorContext& editor, const std::set<AssetHandle>& invalidGraphs, std::vector<CollectedDiagnostic>& diagnostics)
		{
			for (const AssetDiagnostic& diagnostic : editor.GetAssets().GetDiagnostics())
			{
				// An import diagnostic names its asset; the scan's (unreadable .meta files) come from ScanAssets.
				if (!diagnostic.Asset.IsValid()
					|| std::ranges::find(ImportDiagnosticCodes, std::string_view(diagnostic.Code)) == ImportDiagnosticCodes.end())
				{
					continue;
				}
				if (diagnostic.Code == AssetImportFailedCode && invalidGraphs.contains(diagnostic.Asset))
					continue;
				DiagnosticSite site;
				site.File = diagnostic.Path;
				site.Subject = diagnostic.Subject.empty() ? diagnostic.Asset.ToString() : diagnostic.Subject;
				CollectedDiagnostic collected = MakeDiagnostic(diagnostic.Code, diagnostic.Severity, diagnostic.Message, site, diagnostic.Hint, false);
				collected.Diagnostic.Asset = diagnostic.Asset.ToString();
				diagnostics.push_back(std::move(collected));
			}
		}

		// The asset references in the project's material, sprite sheet, tilemap and prefab files: the registered main assets of
		// the Material, SpriteSheet, Tilemap and Prefab importers (a glTF's materials reference its own textures and are checked
		// by its import).
		static void CheckAssetFiles(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const TypeRegistry& registry = editor.GetTypeRegistry();
			for (const AssetRecord* record : editor.GetAssets().GetRegistry().GetRecords())
			{
				const AssetMetadata& metadata = record->Metadata;
				const bool isMaterial = metadata.Kind == AssetMetaKind::Asset && metadata.Importer == "Material";
				const bool isSpriteSheet = metadata.Kind == AssetMetaKind::Asset && metadata.Importer == "SpriteSheet";
				const bool isTilemap = metadata.Kind == AssetMetaKind::Asset && metadata.Importer == "Tilemap";
				const bool isPrefab = metadata.Kind == AssetMetaKind::Asset && metadata.Importer == "Prefab";
				if (!isMaterial && !isSpriteSheet && !isTilemap && !isPrefab)
					continue;
				const Result<std::string> text = editor.GetVfs().ReadText(record->SourcePath);
				// An unreadable file is the import's to report (ASSET_IMPORT_FAILED).
				if (!text.has_value())
					continue;
				const Result<Json> document = JsonReader::Parse(*text);
				if (!document.has_value() || !document->is_object())
					continue;
				const std::string file(record->SourcePath.GetPath());
				if (isMaterial || isSpriteSheet || isTilemap)
				{
					// A sprite sheet's texture is checked as a material's (Docs/Decisions/0029-m18-contract.md decision 17), and a
					// tilemap's palette sheets as a sprite sheet's texture (Docs/Decisions/0032-m21-contract.md decision 23).
					const StructInfo* type = registry.FindStruct(isMaterial ? "Material" : isSpriteSheet ? "SpriteSheet"
																										 : "Tilemap");
					if (type == nullptr)
						continue;
					const std::string_view what = isMaterial ? "material" : isSpriteSheet ? "sprite sheet"
																						  : "tilemap";
					const auto visit = [&](const EntityRefSite& reference, AssetHandle handle, std::string_view acceptedType)
					{
						DiagnosticSite site;
						site.File = file;
						site.Field = reference.Field;
						site.Subject = MakeReferenceSubject(reference, handle);
						const auto describe = [&reference, what]()
						{
							return std::format("'{}' of the {}", reference.Field, what);
						};
						CheckAssetReference(editor, handle, acceptedType, site, describe, diagnostics);
					};
					VisitFieldAssetRefs(*document, type->GetFields(), visit);
					continue;
				}

				const auto entities = document->find("Entities");
				if (entities == document->end() || !entities->is_array())
					continue;
				for (const Json& entity : *entities)
				{
					if (!entity.is_object())
						continue;
					const auto id = entity.find("ID");
					const auto components = entity.find("Components");
					if (id == entity.end() || !id->is_string() || components == entity.end() || !components->is_object())
						continue;
					DiagnosticSite site;
					site.File = file;
					site.Entity = JsonReader(*id).ReadString().value_or(std::string());
					for (auto component = components->begin(); component != components->end(); ++component)
					{
						const ComponentInfo* info = registry.FindComponent(component.key());
						if (info == nullptr || !component.value().is_object())
							continue;
						const auto owner = [&site]()
						{
							return std::format("entity {} of the prefab", site.Entity);
						};
						CheckComponentAssets(editor, *info, component.value(), site, owner, diagnostics);
					}
				}
			}
		}

		// TILEMAP_FRAME_OUT_OF_RANGE (M21, Docs/Decisions/0032-m21-contract.md decision 30): every palette entry of a tilemap
		// file (a registered main asset of the Tilemap importer) whose Frame its sprite sheet lacks, once per entry, on the file
		// with Field "Palette[<i>].Frame" (FindTilemapPaletteIssues, the sheets loaded through the editor's asset manager). A
		// file that does not read is the import's to report (ASSET_IMPORT_FAILED), a sheet that is missing or of another type
		// CheckAssetFiles' (ASSET_MISSING, ASSET_TYPE_MISMATCH).
		static void CheckTilemapFrames(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const TypeRegistry& registry = editor.GetTypeRegistry();
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			for (const AssetRecord* record : editor.GetAssets().GetRegistry().GetRecords())
			{
				const AssetMetadata& metadata = record->Metadata;
				if (metadata.Kind != AssetMetaKind::Asset || metadata.Importer != "Tilemap")
					continue;
				const Result<std::string> text = editor.GetVfs().ReadText(record->SourcePath);
				if (!text.has_value())
					continue;
				TilemapLoadReport report;
				const Result<TilemapData> tilemap = TilemapFromText(*text, registry, report);
				if (!tilemap.has_value())
					continue;
				for (const TilemapPaletteIssue& issue : FindTilemapPaletteIssues(*tilemap, *assets))
				{
					DiagnosticSite site;
					site.File = std::string(record->SourcePath.GetPath());
					site.Field = std::format("Palette[{}].Frame", issue.Entry);
					CollectedDiagnostic collected = MakeDiagnostic(TilemapFrameOutOfRangeCode, DiagnosticSeverity::Warning,
						std::format("palette entry {} of the tilemap names frame {} of sprite sheet '{}', which has {} frames; the cells holding it draw nothing",
							issue.Entry, issue.Frame, assets->GetReferencePath(issue.Sheet), issue.FrameCount),
						site, "set the entry's Frame below the sheet's frame count, add the frame to the sheet, or repaint the cells", false);
					collected.Diagnostic.Asset = metadata.Handle.ToString();
					diagnostics.push_back(std::move(collected));
				}
			}
		}

		// SPRITE_FRAME_OUTSIDE_TEXTURE (M21's milestone review; Scene/SpriteValidation.h): every frame of a sprite sheet (a
		// registered main asset of the SpriteSheet importer, loaded through the editor's asset manager) that extends past its
		// texture's size, once per frame on the sheet's file with Field "Frames[<i>].Rect", and every palette entry of a
		// tilemap file that names such a frame, once per entry with Field "Palette[<i>].Frame" (FindSpriteFramesOutsideTexture,
		// the texture's imported width and height). A sheet or tilemap that does not load or read is the import's to report
		// (ASSET_IMPORT_FAILED), a texture or sheet that is missing or of another type CheckAssetFiles' (ASSET_MISSING,
		// ASSET_TYPE_MISMATCH), and a frame index past the sheet's frames TILEMAP_FRAME_OUT_OF_RANGE.
		static void CheckSpriteFrameTextures(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			AssetManager* assets = editor.GetEngine().GetAssetManager();
			if (assets == nullptr)
				return;
			// Each sheet checked once: its texture and the frames past it, by frame index (none for a sheet that does not load).
			struct CheckedSheet
			{
				AssetHandle Texture{};
				std::map<uint32_t, SpriteFrameTextureIssue> Frames{};
			};
			std::map<AssetHandle, CheckedSheet> sheets;
			const auto check = [assets, &sheets](AssetHandle handle) -> const CheckedSheet&
			{
				if (const auto found = sheets.find(handle); found != sheets.end())
					return found->second;
				CheckedSheet& checked = sheets[handle];
				if (assets->GetAssetType(handle) != AssetType::SpriteSheet)
					return checked;
				const Result<AssetRef<Asset>> loaded = assets->Load(handle);
				const AssetRef<SpriteSheetData> sheet = loaded.has_value() ? AssetCast<SpriteSheetData>(*loaded) : nullptr;
				if (sheet == nullptr)
					return checked;
				checked.Texture = sheet->Texture.GetHandle();
				for (const SpriteFrameTextureIssue& issue : FindSpriteFramesOutsideTexture(*sheet, *assets))
					checked.Frames.emplace(issue.Frame, issue);
				return checked;
			};
			const std::string_view hint = "keep the frame's X + Width within the texture's width and Y + Height within its height, or reimport the "
										  "texture at the size the frames expect";
			const TypeRegistry& registry = editor.GetTypeRegistry();
			for (const AssetRecord* record : editor.GetAssets().GetRegistry().GetRecords())
			{
				const AssetMetadata& metadata = record->Metadata;
				if (metadata.Kind != AssetMetaKind::Asset)
					continue;
				const std::string file(record->SourcePath.GetPath());
				if (metadata.Importer == "SpriteSheet")
				{
					const CheckedSheet& sheet = check(metadata.Handle);
					for (const auto& [frame, issue] : sheet.Frames)
					{
						DiagnosticSite site;
						site.File = file;
						site.Field = std::format("Frames[{}].Rect", frame);
						CollectedDiagnostic collected = MakeDiagnostic(SpriteFrameOutsideTextureCode, DiagnosticSeverity::Warning,
							std::format("frame {} of the sprite sheet ends at texel ({}, {}), past its texture '{}' of {} x {} texels; it samples the texture's "
										"edge texels there",
								frame, issue.Right, issue.Bottom, assets->GetReferencePath(sheet.Texture), issue.TextureWidth, issue.TextureHeight),
							site, std::string(hint), false);
						collected.Diagnostic.Asset = metadata.Handle.ToString();
						diagnostics.push_back(std::move(collected));
					}
					continue;
				}
				if (metadata.Importer != "Tilemap")
					continue;
				const Result<std::string> text = editor.GetVfs().ReadText(record->SourcePath);
				if (!text.has_value())
					continue;
				TilemapLoadReport report;
				const Result<TilemapData> tilemap = TilemapFromText(*text, registry, report);
				if (!tilemap.has_value())
					continue;
				for (size_t entry = 0; entry < tilemap->Palette.size(); ++entry)
				{
					const TilemapTile& tile = tilemap->Palette[entry];
					if (!tile.Sheet.GetHandle().IsValid())
						continue;
					const CheckedSheet& sheet = check(tile.Sheet.GetHandle());
					const auto found = sheet.Frames.find(tile.Frame);
					if (found == sheet.Frames.end())
						continue;
					DiagnosticSite site;
					site.File = file;
					site.Field = std::format("Palette[{}].Frame", entry);
					CollectedDiagnostic collected = MakeDiagnostic(SpriteFrameOutsideTextureCode, DiagnosticSeverity::Warning,
						std::format("palette entry {} of the tilemap names frame {} of sprite sheet '{}', which ends at texel ({}, {}), past its texture of {} x {} "
									"texels; the cells holding it sample the texture's edge texels there",
							entry, tile.Frame, assets->GetReferencePath(tile.Sheet.GetHandle()), found->second.Right, found->second.Bottom,
							found->second.TextureWidth, found->second.TextureHeight),
						site, "fix the sheet's frame, or name another frame", false);
					collected.Diagnostic.Asset = metadata.Handle.ToString();
					diagnostics.push_back(std::move(collected));
				}
			}
		}

		// PREFAB_CYCLE (M20, Docs/Decisions/0031-m20-contract.md decision 8): every prefab file whose document nests itself,
		// directly or through other prefabs. The nesting graph is read from the files: the Prefab component of each instance
		// in a prefab's document names the prefab it nests. One Error on each prefab on a cycle.
		static void CheckPrefabNesting(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const TypeRegistry& registry = editor.GetTypeRegistry();
			const ComponentInfo* instanceInfo = registry.FindComponent<PrefabInstanceComponent>();
			if (instanceInfo == nullptr)
				return;
			std::map<AssetHandle, std::set<AssetHandle>> nests; // prefab -> the prefabs its document nests
			std::map<AssetHandle, std::string> files;
			for (const AssetRecord* record : editor.GetAssets().GetRegistry().GetRecords())
			{
				const AssetMetadata& metadata = record->Metadata;
				if (metadata.Kind != AssetMetaKind::Asset || metadata.Importer != "Prefab")
					continue;
				files.emplace(metadata.Handle, std::string(record->SourcePath.GetPath()));
				// An unreadable or malformed file is the import's to report (ASSET_IMPORT_FAILED).
				const Result<std::string> text = editor.GetVfs().ReadText(record->SourcePath);
				if (!text.has_value())
					continue;
				const Result<Json> document = JsonReader::Parse(*text);
				if (!document.has_value() || !document->is_object())
					continue;
				const auto entities = document->find("Entities");
				if (entities == document->end() || !entities->is_array())
					continue;
				std::set<AssetHandle>& nested = nests[metadata.Handle];
				for (const Json& entity : *entities)
				{
					const auto components = entity.is_object() ? entity.find("Components") : entity.end();
					if (!entity.is_object() || components == entity.end() || !components->is_object())
						continue;
					const auto instance = components->find(instanceInfo->GetName());
					if (instance == components->end() || !instance->is_object())
						continue;
					const auto prefab = instance->find("Prefab");
					if (prefab == instance->end())
						continue;
					if (const Result<UUID> handle = JsonReader(*prefab).ReadUUID(); handle && handle->IsValid())
						nested.insert(*handle);
				}
			}

			for (const auto& [prefab, file] : files)
			{
				// On a cycle when it reaches itself through the prefabs it nests.
				std::set<AssetHandle> seen;
				std::vector<AssetHandle> pending{ prefab };
				bool cycle = false;
				while (!pending.empty() && !cycle)
				{
					const auto found = nests.find(pending.back());
					pending.pop_back();
					if (found == nests.end())
						continue;
					for (const AssetHandle next : found->second)
					{
						cycle = cycle || next == prefab;
						if (seen.insert(next).second)
							pending.push_back(next);
					}
				}
				if (!cycle)
					continue;
				DiagnosticSite site;
				site.File = file;
				site.Subject = prefab.ToString();
				CollectedDiagnostic collected = MakeDiagnostic(PrefabCycleCode, DiagnosticSeverity::Error,
					"the prefab nests itself, directly or through other prefabs, so a change of it could never finish propagating", site,
					"remove the nested instance that closes the cycle from one of the prefab files", false);
				collected.Diagnostic.Asset = prefab.ToString();
				diagnostics.push_back(std::move(collected));
			}
		}

		// The parts of a pointer "/Entities/<i>/Components/Script/Scripts/<s>/Fields/<name>[/...]" (MapScriptFieldLoadCode),
		// a value of a slot of an entity's own Script component: the entity's index, the slot's index and "/<name>[/...]".
		struct ScriptFieldPointer
		{
			size_t Entity = 0;
			size_t Slot = 0;
			std::string_view Value{};
		};

		// The decimal index that `text` starts with, up to its next '/', and the rest of `text` from that '/'; nullopt when
		// `text` does not start with digits followed by '/'.
		static std::optional<std::pair<size_t, std::string_view>> ParsePointerIndex(std::string_view text)
		{
			const size_t end = text.find('/');
			if (end == std::string_view::npos || end == 0)
				return std::nullopt;
			size_t index = 0;
			const auto [last, parsed] = std::from_chars(text.data(), text.data() + end, index);
			if (parsed != std::errc() || last != text.data() + end)
				return std::nullopt;
			return std::pair{ index, text.substr(end) };
		}

		static std::optional<ScriptFieldPointer> ParseScriptFieldPointer(std::string_view pointer)
		{
			constexpr std::string_view EntitiesPointer = "/Entities/";
			constexpr std::string_view SlotsPointer = "/Components/Script/Scripts/";
			constexpr std::string_view FieldsPointer = "/Fields/";
			if (!pointer.starts_with(EntitiesPointer))
				return std::nullopt;
			const auto entity = ParsePointerIndex(pointer.substr(EntitiesPointer.size()));
			if (!entity.has_value() || !entity->second.starts_with(SlotsPointer))
				return std::nullopt;
			const auto slot = ParsePointerIndex(entity->second.substr(SlotsPointer.size()));
			if (!slot.has_value() || !slot->second.starts_with(FieldsPointer) || slot->second.size() == FieldsPointer.size())
				return std::nullopt;
			return ScriptFieldPointer{ entity->first, slot->first, slot->second.substr(FieldsPointer.size() - 1) };
		}

		// The Script asset handle of slot `slot` of the Script component of entity `index` of a scene or prefab document, or
		// the invalid handle when it names none.
		static AssetHandle FindEntityScriptHandle(const Json& document, size_t index, size_t slot)
		{
			if (!document.is_object())
				return {};
			const auto entities = document.find("Entities");
			if (entities == document.end() || !entities->is_array() || index >= entities->size())
				return {};
			const Json& entity = (*entities)[index];
			const auto components = entity.is_object() ? entity.find("Components") : entity.end();
			if (!entity.is_object() || components == entity.end() || !components->is_object())
				return {};
			const auto script = components->find("Script");
			if (script == components->end() || !script->is_object())
				return {};
			const auto slots = script->find("Scripts");
			if (slots == script->end() || !slots->is_array() || slot >= slots->size() || !(*slots)[slot].is_object())
				return {};
			const Json& entry = (*slots)[slot];
			const auto handle = entry.find("Script");
			return handle != entry.end() && handle->is_string() ? JsonReader(*handle).ReadUUID().value_or(AssetHandle()) : AssetHandle();
		}

		// Whether the Script.Fields values of an entity whose script is `handle` resolve against declared fields: `handle`
		// names a registered Script asset whose fields load and which is a Behaviour. Validate checks only those values
		// (CheckSceneScripts, CheckPrefabScriptFields); the asset reference, SCRIPT_NOT_A_BEHAVIOUR and script source checks
		// report the others' scripts, never their values.
		static bool HasDeclaredScriptFields(const EditorContext& editor, AssetHandle handle)
		{
			const EditorScriptService* service = editor.GetScriptService();
			if (service == nullptr || !handle.IsValid() || editor.GetAssets().GetAssetType(handle) != AssetType::Script)
				return false;
			const Result<AssetRef<ScriptData>> declared = service->GetFields(handle);
			return declared.has_value() && (*declared)->Kind == ScriptKind::Behaviour;
		}

		// The Script component field values of the project's prefab files, under the codes and at the place a scene's values
		// get (CheckSceneScripts): SCRIPT_UNKNOWN_FIELD_OVERRIDE or SCRIPT_FIELD_TYPE_MISMATCH on the prefab file and entity,
		// component "Script", field "Scripts[<slot>].Fields.<name>". They are found as the strict open and the exporter find them
		// (ProjectValidator::FindScriptFieldProblems), so the three name the same code for the same entity (ADR 0026, friction
		// S1-04). An entity whose script is not a registered Behaviour with loadable fields is left out there, as
		// CheckSceneScripts leaves it: the asset reference, SCRIPT_NOT_A_BEHAVIOUR and script source checks report it.
		static Status CheckPrefabScriptFields(const EditorContext& editor, std::vector<CollectedDiagnostic>& diagnostics)
		{
			if (editor.GetScriptService() == nullptr)
				return {};
			for (const AssetRecord* record : editor.GetAssets().GetRegistry().GetRecords())
			{
				const AssetMetadata& metadata = record->Metadata;
				if (metadata.Kind != AssetMetaKind::Asset || metadata.Importer != "Prefab")
					continue;
				ENGINE_TRY_ASSIGN(const std::vector<LoadDiagnostic> problems, ProjectValidator::FindScriptFieldProblems(editor, record->SourcePath));
				const std::string file(record->SourcePath.GetPath());
				for (const LoadDiagnostic& problem : problems)
				{
					// "/Entities/<i>/Components/Script/Scripts/<s>/Fields/<name>[/<inside the value>]" (MapScriptFieldLoadCode).
					const std::optional<ScriptFieldPointer> parsed = ParseScriptFieldPointer(problem.JsonPointer);
					if (!parsed.has_value())
						continue;
					const std::string_view value = parsed->Value; // "/<name>[/...]"
					const std::string name = FirstPointerSegment(value);
					if (name.empty())
						continue;
					const size_t nameEnd = value.find('/', 1);
					const std::string_view inside = nameEnd == std::string_view::npos ? std::string_view() : value.substr(nameEnd);

					DiagnosticSite site{ .File = file, .Entity = FormatOptionalUUID(problem.Entity), .Component = "Script", .Field = MakeScriptSlotSiteField(parsed->Slot) + ".Fields." + name, .Subject = name };
					if (problem.Code == ScriptUnknownOverrideCode)
					{
						diagnostics.push_back(MakeDiagnostic(ScriptUnknownOverrideCode, DiagnosticSeverity::Error,
							std::format("script declares no field '{}'; the prefab's value is preserved", name), site,
							"remove or rename the value to a declared field", false));
						continue;
					}
					site.Subject = name + std::string(inside);
					diagnostics.push_back(MakeDiagnostic(ScriptFieldMismatchCode, DiagnosticSeverity::Error,
						std::format("{}{}: {}; the declared default is used", name, inside, problem.Message), site,
						"correct the value to match its declared type and constraints", false));
				}
			}
			return {};
		}

		// Sorts `diagnostics` (by file, entity, code, component, field, id) and drops repeats of one id: the same problem found
		// twice (two load diagnostics of one code at one pointer) is one diagnostic, so ids are unique within a report.
		static void SortDiagnostics(std::vector<CollectedDiagnostic>& diagnostics)
		{
			std::sort(diagnostics.begin(), diagnostics.end(), [](const CollectedDiagnostic& left, const CollectedDiagnostic& right)
			{
				const ProjectDiagnostic& a = left.Diagnostic;
				const ProjectDiagnostic& b = right.Diagnostic;
				return std::tie(a.File, a.Entity, a.Code, a.Component, a.Field, a.Id) < std::tie(b.File, b.Entity, b.Code, b.Component, b.Field, b.Id);
			});
			const auto repeats = std::unique(diagnostics.begin(), diagnostics.end(), [](const CollectedDiagnostic& left, const CollectedDiagnostic& right)
			{
				return left.Diagnostic.Id == right.Diagnostic.Id;
			});
			diagnostics.erase(repeats, diagnostics.end());

			std::set<std::string> ids;
			for (const CollectedDiagnostic& collected : diagnostics)
				ENGINE_ASSERT(ids.insert(collected.Diagnostic.Id).second, "Diagnostic id '{}' appears twice in one report", collected.Diagnostic.Id);
		}

		static ValidationReport MakeReport(const std::vector<CollectedDiagnostic>& diagnostics)
		{
			ValidationReport report;
			report.Diagnostics.reserve(diagnostics.size());
			for (const CollectedDiagnostic& collected : diagnostics)
			{
				if (collected.Diagnostic.Severity == DiagnosticSeverity::Error)
					++report.ErrorCount;
				else
					++report.WarningCount;
				report.Diagnostics.push_back(collected.Diagnostic);
			}
			return report;
		}

		// Whether `record` is a Graph-imported source (Docs/Decisions/0035-m24-contract.md decision 2): a .graph file, a Script
		// asset whose importer is Graph.
		static bool IsGraphSource(const AssetRecord& record)
		{
			return record.Metadata.Kind == AssetMetaKind::Asset && record.Metadata.Importer == GraphImporter::Id;
		}

		// The node library of the engine's frozen script API registry, the library the exporter builds too and the same library
		// (equal fingerprint) the importer builds from the editor's load-time pure script API (decisions 9 and 24; ADR 0041
		// decision 3), built once per validation at the first graph that needs it.
		static Result<const GraphNodeLibrary*> GetGraphLibrary(const EditorContext& editor, GraphChecks& checks)
		{
			if (!checks.Library)
			{
				ENGINE_TRY_ASSIGN(checks.Library, GraphNodeLibrary::Create(editor.GetEngine().GetScriptApiRegistry()));
			}
			return checks.Library.get();
		}

		// A graph source's document, read as GraphImporter reads it: strictly, with the editor's types.
		static Result<GraphDocument> ReadGraphSource(const EditorContext& editor, std::string_view text)
		{
			GraphLoadReport report;
			return GraphFromText(text, editor.GetTypeRegistry(), report, true);
		}

		// One graph finding of `code` on the source `source`, at the JSON pointer `pointer` (its Field), the message its
		// subject, so two findings at one pointer keep apart.
		static CollectedDiagnostic MakeGraphDiagnostic(std::string_view code, DiagnosticSeverity severity, const GraphSource& source, std::string pointer,
			std::string message, std::string_view hint)
		{
			const DiagnosticSite site{ .File = std::string(source.Path.GetPath()), .Field = std::move(pointer), .Subject = message };
			CollectedDiagnostic collected = MakeDiagnostic(code, severity, std::move(message), site, std::string(hint), false);
			collected.Diagnostic.Asset = source.Handle.ToString();
			return collected;
		}

		// The graph checks of one Graph-imported source (M24, Docs/Decisions/0035-m24-contract.md decision 5), from the
		// validator's own read of the file, as the importer reads it. GRAPH_INVALID once per issue of a source that does not
		// read (a parse error at its line, a structural rule at its pointer: the importer's document failure) or per
		// ValidateGraph issue, Incomplete ones included, located at its JSON pointer and naming its node; then, while no issue
		// but Incomplete ones remains (graph.read's rule: the reachability follows only valid links), GRAPH_UNREACHABLE_NODE
		// once per statement no event's flow reaches, at "/Nodes/<i>". A graph reported GRAPH_INVALID joins checks.Invalid:
		// its import fails for that cause, which this code reports once, never as a second ASSET_IMPORT_FAILED
		// (CollectImportDiagnostics). A file that cannot be read is the import's to report (ASSET_IMPORT_FAILED).
		static Status CheckGraphSource(const EditorContext& editor, const GraphSource& source, GraphChecks& checks, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const Result<std::string> text = editor.GetVfs().ReadText(source.Path);
			if (!text.has_value())
				return {};
			const Result<GraphDocument> graph = ReadGraphSource(editor, *text);
			if (!graph.has_value())
			{
				const Error& error = graph.error();
				if (error.GetIssues().empty())
				{
					const ErrorLocation& location = error.GetLocation();
					std::string message = error.GetMessageText();
					if (location.Line != 0)
						message = std::format("line {}, column {}: {}", location.Line, location.Column, message);
					CollectedDiagnostic collected = MakeGraphDiagnostic(GraphInvalidCode, DiagnosticSeverity::Error, source,
						location.JsonPointer.value_or(std::string()), std::move(message), GraphInvalidHint);
					collected.Diagnostic.Line = location.Line;
					diagnostics.push_back(std::move(collected));
				}
				for (const ErrorIssue& issue : error.GetIssues())
					diagnostics.push_back(MakeGraphDiagnostic(GraphInvalidCode, DiagnosticSeverity::Error, source, issue.JsonPointer, issue.Message, GraphInvalidHint));
				checks.Invalid.insert(source.Handle);
				return {};
			}
			ENGINE_TRY_ASSIGN(const GraphNodeLibrary* library, GetGraphLibrary(editor, checks));
			bool blocking = false;
			for (const GraphIssue& issue : ValidateGraph(*graph, *library))
			{
				diagnostics.push_back(MakeGraphDiagnostic(GraphInvalidCode, DiagnosticSeverity::Error, source, issue.JsonPointer, issue.Message, GraphInvalidHint));
				checks.Invalid.insert(source.Handle);
				blocking = blocking || !issue.Incomplete;
			}
			if (blocking)
				return {};
			for (const uint32_t id : FindUnreachableGraphNodes(*graph, *library))
			{
				const auto node = std::ranges::lower_bound(graph->Nodes, id, {}, &GraphNode::Id);
				if (node == graph->Nodes.end() || node->Id != id)
					continue;
				diagnostics.push_back(MakeGraphDiagnostic(GraphUnreachableNodeCode, DiagnosticSeverity::Warning, source,
					std::format("/Nodes/{}", node - graph->Nodes.begin()),
					std::format("node {} ({}) is a statement that no event's flow reaches, so it never runs", id, node->Kind), GraphUnreachableHint));
			}
			return {};
		}

		// The script sources of `scope` (Asset/ScriptData.h's script source rule, Docs/Decisions/0035-m24-contract.md decisions
		// 5 and 9): with the project scope every .luau file below Assets/ and every registered Graph-imported source; with the
		// scene scope the sources of the open scene's script slots, a .luau to the script service's Luau check and a .graph
		// to the graph checks (CheckGraphSource), never to the Luau check, which refuses it.
		static Status CheckScriptSources(const EditorContext& editor, ValidationScope scope, GraphChecks& graphChecks, std::vector<CollectedDiagnostic>& diagnostics)
		{
			std::vector<VfsPath> paths;
			std::vector<GraphSource> graphs;
			const AssetRegistry& registry = editor.GetAssets().GetRegistry();
			if (scope == ValidationScope::Project)
			{
				ENGINE_TRY_ASSIGN(const VfsPath root, VfsPath::Create("project", "Assets"));
				if (!editor.GetVfs().Exists(root))
					return {};
				ENGINE_TRY_ASSIGN(const auto entries, editor.GetVfs().List(root, true));
				for (const auto& entry : entries)
				{
					if (!entry.Info.IsDirectory && entry.Path.GetExtension() == ".luau")
						paths.push_back(entry.Path);
				}
				for (const AssetRecord* record : registry.GetRecords())
				{
					if (IsGraphSource(*record))
						graphs.push_back({ record->SourcePath, record->Metadata.Handle });
				}
			}
			else if (editor.HasScene())
			{
				editor.GetScene().ForEachCanonical([&registry, &paths, &graphs](ConstEntity entity)
				{
					if (!entity.HasComponent<ScriptComponent>())
						return;
					for (const ScriptSlot& slot : entity.GetComponent<ScriptComponent>().Scripts)
					{
						const AssetRecord* record = registry.Find(slot.Script.GetHandle());
						if (record == nullptr || record->Metadata.Type != AssetType::Script || !IsScriptSourcePath(record->SourcePath))
							continue;
						if (record->SourcePath.GetExtension() == GraphFileExtension)
							graphs.push_back({ record->SourcePath, record->Metadata.Handle });
						else
							paths.push_back(record->SourcePath);
					}
				});
			}
			std::ranges::sort(graphs, {}, &GraphSource::Path);
			graphs.erase(std::ranges::unique(graphs, {}, &GraphSource::Path).begin(), graphs.end());
			for (const GraphSource& graph : graphs)
				ENGINE_TRY(CheckGraphSource(editor, graph, graphChecks, diagnostics));
			if (paths.empty())
				return {};
			std::ranges::sort(paths);
			paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
			const EditorScriptService* service = editor.GetScriptService();
			if (service == nullptr)
				return MakeError(ErrorCode::InvalidState, "script validation service is unavailable");
			ENGINE_TRY_ASSIGN(const auto checked, service->Check(paths));
			// The checker's syntax errors (SCRIPT_COMPILE_ERROR) by file and line: ValidateScriptSource finds the same ones.
			std::set<std::pair<std::string, uint32_t>> checkerCompileErrors;
			for (const auto& diagnostic : checked.Diagnostics)
			{
				// The checker's own code: SCRIPT_COMPILE_ERROR for syntax errors, SCRIPT_TYPE_ERROR for type findings.
				const bool compile = diagnostic.Code == ScriptCompileErrorCode;
				if (compile)
					checkerCompileErrors.emplace(diagnostic.File, diagnostic.Line);
				DiagnosticSite site{ .File = diagnostic.File, .Subject = std::format("{}:{}:{}:{}:{}", diagnostic.Line, diagnostic.Column, diagnostic.EndLine, diagnostic.EndColumn, diagnostic.Message) };
				auto finding = MakeDiagnostic(compile ? ScriptCompileErrorCode : ScriptTypeErrorCode, diagnostic.Severity, diagnostic.Message, site,
					std::format("correct the script at {}:{} (range ends at {}:{})", diagnostic.Line, diagnostic.Column, diagnostic.EndLine, diagnostic.EndColumn), false);
				finding.Diagnostic.Line = diagnostic.Line;
				diagnostics.push_back(std::move(finding));
			}
			std::vector<std::string> actions;
			for (const auto& entry : editor.GetProject().GetSettings().Input.Actions)
				actions.push_back(entry.first);
			for (const VfsPath& path : paths)
			{
				ENGINE_TRY_ASSIGN(const std::string source, service->Read(path));
				const auto sourceFindings = Detail::ValidateScriptSource(path.GetPath(), source, actions);
				bool syntaxFailure = false;
				for (const auto& diagnostic : sourceFindings)
				{
					syntaxFailure |= diagnostic.Code == ScriptCompileErrorCode;
					// One syntax error is one finding: the checker already reported it at this line.
					if (diagnostic.Code == ScriptCompileErrorCode && checkerCompileErrors.contains({ diagnostic.File, diagnostic.Line }))
						continue;
					DiagnosticSite site{ .File = diagnostic.File, .Subject = std::format("{}:{}:{}", diagnostic.Line, diagnostic.Column, diagnostic.Message) };
					auto finding = MakeDiagnostic(diagnostic.Code, diagnostic.Severity, diagnostic.Message, site,
						diagnostic.Code == InputUnknownActionCode ? "declare the action in Input.Actions or correct the literal" : "correct the Luau syntax", false);
					finding.Diagnostic.Line = diagnostic.Line;
					diagnostics.push_back(std::move(finding));
				}
				const auto* record = editor.GetAssets().GetRegistry().FindBySourcePath(path);
				if (!syntaxFailure && record != nullptr)
				{
					const AssetHandle handle = record->Metadata.Handle;
					const auto fields = service->GetFields(record->Metadata.Handle);
					std::string failure = fields ? std::string() : fields.error().GetMessageText();
					// Load may legitimately return the last good artifact after a failed reimport. That does not make the
					// latest source valid: report the attempt's diagnostic separately from the preserved asset.
					for (const AssetDiagnostic& attempt : editor.GetAssets().GetDiagnostics())
					{
						if (attempt.Asset == handle && attempt.Code == AssetImportFailedCode)
							failure = attempt.Message;
					}
					if (!failure.empty())
					{
						DiagnosticSite site{ .File = std::string(path.GetPath()) };
						diagnostics.push_back(MakeDiagnostic(ScriptCompileErrorCode, DiagnosticSeverity::Error, std::move(failure), site,
							"correct the load-time script or its required modules", false));
					}
				}
			}
			return {};
		}

		// SCRIPT_COMPUTED_ASSET_LOAD (M19, Docs/Decisions/0030-m19-contract.md decision 21): with Export.PruneUnreferenced on,
		// every computed load (FindScriptAssetLoads) of a script below Assets/ (every script source there by Asset/ScriptData.h's
		// rule, as CheckScriptSources finds them, since an export refreshes the registry first) that Export.Exclude leaves in,
		// at its line (subject "<line>:<column>"), since a pruned export cannot follow it. A script that does not parse adds
		// nothing: its SCRIPT_COMPILE_ERROR says why. A graph's loads are its transpiled text's, scanned as the exporter scans
		// them (M24, Docs/Decisions/0035-m24-contract.md decisions 5 and 24), each at the text's line and its node's JSON
		// pointer (Field); a graph that does not read or transpile adds nothing: its GRAPH_INVALID says why.
		static Status CheckComputedAssetLoads(const EditorContext& editor, GraphChecks& graphChecks, std::vector<CollectedDiagnostic>& diagnostics)
		{
			const ExportSettings& exportSettings = editor.GetProject().GetSettings().Export;
			if (!exportSettings.PruneUnreferenced)
				return {};
			ENGINE_TRY_ASSIGN(const VfsPath root, VfsPath::Create("project", "Assets"));
			if (!editor.GetVfs().Exists(root))
				return {};
			ENGINE_TRY_ASSIGN(const auto entries, editor.GetVfs().List(root, true));
			const EditorScriptService* service = editor.GetScriptService();
			for (const auto& entry : entries)
			{
				if (entry.Info.IsDirectory || !IsScriptSourcePath(entry.Path))
					continue;
				const std::string path(entry.Path.GetPath());
				const bool excluded = std::ranges::any_of(exportSettings.Exclude, [&path](const std::string& glob)
				{
					return MatchesPathGlob(glob, path);
				});
				if (excluded)
					continue;
				std::string source;
				std::optional<GraphDocument> graph;
				std::optional<GraphTranspileResult> transpiled;
				if (entry.Path.GetExtension() == GraphFileExtension)
				{
					const Result<std::string> text = editor.GetVfs().ReadText(entry.Path);
					if (!text.has_value())
						continue;
					Result<GraphDocument> document = ReadGraphSource(editor, *text);
					if (!document.has_value())
						continue;
					ENGINE_TRY_ASSIGN(const GraphNodeLibrary* library, GetGraphLibrary(editor, graphChecks));
					Result<GraphTranspileResult> result = TranspileGraph(*document, *library, path);
					if (!result.has_value())
						continue;
					source = result->Luau;
					graph = std::move(*document);
					transpiled = std::move(*result);
				}
				else
				{
					if (service == nullptr)
						return MakeError(ErrorCode::InvalidState, "script validation service is unavailable");
					ENGINE_TRY_ASSIGN(source, service->Read(entry.Path));
				}
				const Result<std::vector<ScriptAssetLoad>> loads = FindScriptAssetLoads(source, path);
				if (!loads.has_value())
					continue;
				for (const ScriptAssetLoad& load : *loads)
				{
					if (load.Literal)
						continue;
					DiagnosticSite site{ .File = path, .Subject = std::format("{}:{}", load.Line, load.Column) };
					std::string message;
					std::string hint;
					if (transpiled.has_value())
					{
						const uint32_t id = FindGraphNodeAtLine(*transpiled, load.Line);
						const auto node = std::ranges::lower_bound(graph->Nodes, id, {}, &GraphNode::Id);
						const bool found = id != 0 && node != graph->Nodes.end() && node->Id == id;
						if (found)
							site.Field = std::format("/Nodes/{}", node - graph->Nodes.begin());
						message = std::format("{}Assets.Load is given a reference the graph computes (line {} of its transpiled text, graph.read {{luau: true}}), "
											  "so a pruned export (Export.PruneUnreferenced) leaves out an asset only this use names",
							found ? std::format("node {} ({}): ", id, node->Kind) : std::string(), load.Line);
						hint = "give the node's reference a literal path (graph.setValues) instead of a link, reference the asset from an Asset field or a "
							   "component, or turn Export.PruneUnreferenced off";
					}
					else
					{
						message = std::format("Assets.Load is used at {}:{} with a reference the script computes, or in a way the export cannot follow, so a "
											  "pruned export (Export.PruneUnreferenced) leaves out an asset only this use names",
							load.Line, load.Column);
						hint = "pass the path as a string literal, reference the asset from a component or a script field, or turn Export.PruneUnreferenced off";
					}
					auto finding = MakeDiagnostic(ScriptComputedAssetLoadCode, DiagnosticSeverity::Warning, std::move(message), site, std::move(hint), false);
					finding.Diagnostic.Line = load.Line;
					diagnostics.push_back(std::move(finding));
				}
			}
			return {};
		}

		// The project's physics layer table (PhysicsSettings), which the physics checks resolve layer names against; nullopt,
		// logged, when the settings give none (a loaded project's always do: its settings passed the same rules).
		static std::optional<PhysicsLayerTable> MakePhysicsLayers(const EditorContext& context)
		{
			const PhysicsSettings& physics = context.GetProject().GetSettings().Physics;
			Result<PhysicsLayerTable> layers = PhysicsLayerTable::Create(physics.Layers, physics.Collisions);
			if (!layers)
			{
				ENGINE_WARN("Project validator: the physics checks are skipped, the project's physics layers give no layer table: {}", layers.error().ToString());
				return std::nullopt;
			}
			return std::move(*layers);
		}

		// Every diagnostic of `scope`, sorted, with its subject, the asset scan their fixes are planned on and the worlds of the
		// islands it checked (ProjectValidator::Validate's work).
		static Result<Collection> CollectDiagnostics(const EditorContext& context, ValidationScope scope)
		{
			if (!context.HasProject())
				return MakeError(ErrorCode::InvalidState, "no project open; call project.create or project.open");
			if (scope == ValidationScope::Scene && !context.HasScene())
			{
				return std::unexpected(
					Error(ErrorCode::InvalidState, "no scene open to validate").WithHint("open one with scene.open, or validate the scope \"project\""));
			}

			Collection collection;
			std::vector<CollectedDiagnostic>& diagnostics = collection.Diagnostics;
			GraphChecks graphs;
			ENGINE_TRY(CheckScriptSources(context, scope, graphs, diagnostics));
			const std::optional<PhysicsLayerTable> layers = MakePhysicsLayers(context);
			const PhysicsLayerTable* physicsLayers = layers.has_value() ? &*layers : nullptr;
			const std::optional<VfsPath>& openPath = context.GetScenePath();
			const std::string addressedFile = context.HasScene() && openPath.has_value() ? std::string(openPath->GetPath()) : std::string();
			// ADR 0079 decision 1 item 2: the worlds of every island, read for the project scope, and for the scene scope unless
			// the addressed scene was never saved, since no anchor can name it then.
			if (scope == ValidationScope::Project || !addressedFile.empty())
			{
				ENGINE_TRY_ASSIGN(collection.IslandWorlds, FindIslandWorlds(context));
			}
			const IslandWorldMap* islandWorlds = collection.IslandWorlds.get();
			const std::vector<const IslandWorld*> unreadable = FindUnreadableWorlds(islandWorlds);
			if (context.HasScene())
			{
				const CheckedScene open{ &context.GetScene(), addressedFile, CheckedSceneKind::Addressed, physicsLayers, FindWorldsOf(islandWorlds, addressedFile),
					unreadable };
				ENGINE_TRY(CheckScene(context, open, diagnostics));
				// The scene scope reports the unreadable files that keep the addressed island's references from being fixed; the
				// project scope reports every one, after its own checks of the files (below).
				if (scope == ValidationScope::Scene && open.IsIsland())
					ReportUnreadableWorlds(unreadable, diagnostics);
			}

			if (scope == ValidationScope::Project)
			{
				CheckSettings(context, diagnostics);
				ENGINE_TRY(CheckComputedAssetLoads(context, graphs, diagnostics));
				ENGINE_TRY_ASSIGN(collection.Scanned, ScanAssets(context, diagnostics));
				CollectImportDiagnostics(context, graphs.Invalid, diagnostics);
				CheckAssetFiles(context, diagnostics);
				CheckTilemapFrames(context, diagnostics);
				CheckSpriteFrameTextures(context, diagnostics);
				CheckPrefabNesting(context, diagnostics);
				ENGINE_TRY(CheckPrefabScriptFields(context, diagnostics));
				// Every other open scene's in-memory state replaces its file too (M20, Docs/Decisions/0031-m20-contract.md
				// decision 16), in tab order; only the addressed scene's diagnostics are fixable, since fixes edit it alone.
				std::vector<VfsPath> inMemory;
				if (openPath.has_value())
					inMemory.push_back(*openPath);
				for (const Utils::OpenSceneState& open : Utils::ListOpenScenes(context))
				{
					const Scene* scene = open.Addressed ? nullptr : context.FindScene(open.Id);
					if (scene == nullptr)
						continue;
					if (open.Path.has_value())
						inMemory.push_back(*open.Path);
					const std::string file = open.Path.has_value() ? std::string(open.Path->GetPath()) : std::string();
					const CheckedScene other{ scene, file, CheckedSceneKind::OtherOpen, physicsLayers, FindWorldsOf(islandWorlds, file), unreadable };
					ENGINE_TRY(CheckScene(context, other, diagnostics));
				}
				ENGINE_TRY_ASSIGN(const std::vector<VfsPath> scenes, ListSceneFiles(context));
				for (const VfsPath& scene : scenes)
				{
					// An open scene's in-memory state replaces its file (it was checked above).
					if (std::ranges::find(inMemory, scene) != inMemory.end())
						continue;
					ENGINE_TRY(CheckSceneFile(context, scene, physicsLayers, islandWorlds, diagnostics));
				}
				ReportUnreadableWorlds(unreadable, diagnostics);
			}
			SortDiagnostics(diagnostics);
			return collection;
		}

		// Clears the selected dangling references of `entity`'s script slots, each slot's through the schema its validation
		// pinned, in one tracked patch of the fixed slots' Fields.
		static Status FixScriptReferences(EditorContext& editor, Entity entity, const std::vector<const CollectedDiagnostic*>& fixes)
		{
			if (!entity.HasComponent<ScriptComponent>())
				return MakeError(ErrorCode::Conflict, "script component changed after validation");
			std::vector<ScriptSlot> slots = entity.GetComponent<ScriptComponent>().Scripts;
			std::map<size_t, std::vector<const ScriptReferenceFix*>> bySlot;
			for (const CollectedDiagnostic* collected : fixes)
				bySlot[collected->ScriptReference->Slot].push_back(&*collected->ScriptReference);
			for (const auto& [slot, slotFixes] : bySlot)
			{
				if (slot >= slots.size())
					return MakeError(ErrorCode::Conflict, "script component changed after validation");
				ScriptSlot& component = slots[slot];
				std::map<std::string, Json> replacements;
				for (const ScriptReferenceFix* fix : slotFixes)
				{
					if (component.Script.GetHandle() != fix->Script || editor.GetAssets().GetVersion(fix->Script) != fix->Version)
						return MakeError(ErrorCode::Conflict, "script schema changed after validation");
					const auto stored = component.Fields.find(fix->Field);
					if (fix->Stored ? stored == component.Fields.end() || stored->second != *fix->Stored : stored != component.Fields.end())
						return MakeError(ErrorCode::Conflict, "script override changed after validation");
					auto [replacement, inserted] = replacements.try_emplace(fix->Field, fix->Effective.Get());
					static_cast<void>(inserted);
					Json* value = &replacement->second;
					for (const size_t index : fix->Indices)
					{
						if (!value->is_array() || index >= value->size())
							return MakeError(ErrorCode::Conflict, "script reference shape changed after validation");
						value = &(*value)[index];
					}
					*value = nullptr;
				}
				const ScriptReferenceFix& first = *slotFixes.front();
				for (auto& [name, value] : replacements)
				{
					ENGINE_TRY_ASSIGN(const FieldInfo* field, first.Schemas->FindField(first.Script, name));
					ValidationContext validation;
					field->ValidateJson(JsonReader(value), {}, validation);
					ENGINE_TRY(validation.ToStatus("script reference fix"));
					component.Fields.insert_or_assign(name, VariantValue(std::move(value)));
				}
			}
			// Validate the changed fields through their pinned schema, then publish one tracked patch. Revalidating the
			// whole component would reject unrelated legacy overrides that the script contract requires us to preserve.
			entity.Patch<ScriptComponent>([&slots, &bySlot](ScriptComponent& target)
			{
				for (const auto& fixed : bySlot)
					target.Scripts[fixed.first].Fields = std::move(slots[fixed.first].Fields);
			});
			return {};
		}

		// The scene fixes (cameras, audio listeners, adjacent static bodies, dangling references) of the selected diagnostics,
		// as one SceneEdit of the open scene. `worlds` are the worlds that name the open scene (CheckedScene::Worlds): a reference
		// to one of their entities is never cleared.
		static Status FixOpenScene(EditorContext& editor, const std::vector<const CollectedDiagnostic*>& selected, const std::vector<const IslandWorld*>& worlds)
		{
			const bool hasSceneFix = std::ranges::any_of(selected, [](const CollectedDiagnostic* collected)
			{
				return collected->Diagnostic.Code != BuildSceneMissingCode && !collected->Scan.has_value();
			});
			if (!hasSceneFix)
				return {};
			ENGINE_ASSERT(editor.HasScene(), "A scene fix needs the open scene");

			Scene& scene = editor.GetScene();
			SceneEdit edit(editor, std::string(FixLabel));
			for (const CollectedDiagnostic* collected : selected)
			{
				const std::string& code = collected->Diagnostic.Code;
				if (code != SceneMultiplePrimaryCamerasCode && code != SceneNoPrimaryCameraCode)
					continue;
				// The cameras CheckCameras counts (M52: a target camera's Primary stays as its author left it).
				std::vector<Entity> cameras;
				scene.ForEachCanonical([&cameras](Entity entity)
				{
					if (IsViewCamera(entity))
						cameras.push_back(entity);
				});
				// Several Primary cameras: the first in canonical order stays Primary. No Primary camera: the only one becomes it
				// (the diagnostic is auto-fixable only then).
				bool keptPrimary = false;
				for (const Entity camera : cameras)
				{
					const bool primary = camera.GetComponent<CameraComponent>().Primary;
					const bool wanted = code == SceneNoPrimaryCameraCode ? cameras.size() == 1 : (primary && !keptPrimary);
					keptPrimary = keptPrimary || wanted;
					if (primary == wanted)
						continue;
					Json patch = Json::object();
					patch["Primary"] = wanted;
					ENGINE_TRY(ComponentAccess::PatchComponentJson(camera, "Camera", patch));
				}
			}

			// Several primary audio listeners: each diagnostic names one after the first, whose Primary is cleared.
			for (const CollectedDiagnostic* collected : selected)
			{
				if (collected->Diagnostic.Code != AudioMultiplePrimaryListenersCode)
					continue;
				const std::optional<UUID> id = UUID::FromString(collected->Diagnostic.Entity);
				const Entity listener = id.has_value() ? scene.FindEntityByID(*id) : Entity();
				if (!listener.IsValid() || !listener.HasComponent<AudioListenerComponent>() || !listener.GetComponent<AudioListenerComponent>().Primary)
					continue;
				Json patch = Json::object();
				patch["Primary"] = false;
				ENGINE_TRY(ComponentAccess::PatchComponentJson(listener, "AudioListener", patch));
			}

			// Adjacent implicit static bodies (M11): a Static RigidBody on each fix target joins the bodies below it into one
			// static compound. A target below another selected target is left alone: the upper one's RigidBody gathers its
			// pieces too, which makes one compound instead of two.
			std::set<UUID> targets;
			for (const CollectedDiagnostic* collected : selected)
			{
				if (collected->Diagnostic.Code == PhysicsAdjacentStaticBodiesCode && collected->FixTarget.IsValid())
					targets.insert(collected->FixTarget);
			}
			for (const UUID target : targets)
			{
				const Entity entity = scene.FindEntityByID(target);
				if (!entity.IsValid() || entity.HasComponent<RigidBodyComponent>())
					continue;
				bool belowAnotherTarget = false;
				for (Entity ancestor = entity.GetParent(); ancestor.IsValid() && !belowAnotherTarget; ancestor = ancestor.GetParent())
					belowAnotherTarget = targets.contains(ancestor.GetUUID());
				if (belowAnotherTarget)
					continue;
				Json body = Json::object();
				body["Type"] = "Static";
				ENGINE_TRY(ComponentAccess::AddComponent(entity, "RigidBody", &body));
			}

			// Dangling references: every selected one of a component is cleared in one write of that component.
			std::map<std::pair<UUID, std::string>, std::vector<const CollectedDiagnostic*>> references;
			for (const CollectedDiagnostic* collected : selected)
			{
				if (collected->Diagnostic.Code != EntityDanglingReferenceCode)
					continue;
				const std::optional<UUID> id = UUID::FromString(collected->Diagnostic.Entity);
				if (id.has_value())
					references[{ *id, collected->Diagnostic.Component }].push_back(collected);
			}
			for (const auto& [key, fixes] : references)
			{
				const Entity entity = scene.FindEntityByID(key.first);
				const ComponentInfo* info = editor.GetTypeRegistry().FindComponent(key.second);
				if (!entity.IsValid() || info == nullptr)
					continue;
				if (fixes.front()->ScriptReference)
				{
					ENGINE_TRY(FixScriptReferences(editor, entity, fixes));
					continue;
				}
				ENGINE_TRY_ASSIGN(Json component, ComponentAccess::GetComponentJson(entity, key.second));
				const auto visit = [&scene, &fixes, &worlds](const EntityRefSite& site, UUID id)
				{
					if (scene.FindEntityByID(id).IsValid() || IsWorldEntity(worlds, id))
						return false;
					const std::string subject = MakeReferenceSubject(site, id);
					return std::ranges::any_of(fixes, [&site, &subject](const CollectedDiagnostic* fix)
					{
						return fix->Diagnostic.Field == site.Field && fix->Subject == subject;
					});
				};
				VisitComponentEntityRefs(component, *info, visit);
				ENGINE_TRY(ComponentAccess::SetComponentJson(entity, key.second, component));
			}
			ENGINE_TRY(edit.Commit());
			return {};
		}

		// The settings fix of the selected BUILD_SCENE_MISSING diagnostics: one ProjectSettingsCommand removing their entries.
		static Status FixSettings(EditorContext& editor, const std::vector<const CollectedDiagnostic*>& selected)
		{
			std::set<std::string> removed;
			for (const CollectedDiagnostic* collected : selected)
			{
				if (collected->Diagnostic.Code == BuildSceneMissingCode)
					removed.insert(collected->Subject);
			}
			if (removed.empty())
				return {};

			Json scenes = Json::array();
			for (const std::string& scene : editor.GetProject().GetSettings().Export.BuildScenes)
			{
				if (!removed.contains(scene))
					scenes.push_back(scene);
			}
			Json patch = Json::object();
			patch["Export"] = Json::object();
			patch["Export"]["BuildScenes"] = std::move(scenes);
			ENGINE_TRY_ASSIGN(Scope<ProjectSettingsCommand> command,
				ProjectSettingsCommand::CreateFromPatch(editor, patch, std::string(FixLabel), InputActionCheck::Refuse));
			ENGINE_TRY(editor.Execute(std::move(command)));
			return {};
		}

		// The trash folder of one .meta moved there by a fix (§12.3: Library/Trash/<handle>, or the first free -<n> variant).
		static Result<VfsPath> MakeTrashDirectory(const EditorContext& editor, AssetHandle handle)
		{
			const std::string name = handle.IsValid() ? handle.ToString() : std::string("meta");
			for (uint32_t index = 1;; ++index)
			{
				const std::string entry = index == 1 ? name : std::format("{}-{}", name, index);
				ENGINE_TRY_ASSIGN(VfsPath directory, VfsPath::Create("project", std::format("Library/Trash/{}", entry)));
				if (!editor.GetVfs().Exists(directory))
					return directory;
			}
		}

		// A RewriteImporter fix's .meta text with its null Settings replaced by the new importer's complete defaults (§6.4:
		// a .meta stores every settings field), for an importer that has settings.
		static Result<std::string> CompleteRewrittenMeta(const EditorContext& editor, std::string_view planned)
		{
			ENGINE_TRY_ASSIGN(AssetMetadata metadata, ParseAssetMetadata(planned));
			Result<VariantValue> defaults = editor.GetAssets().MergeImportSettings(metadata.Importer, VariantValue(), Json());
			if (defaults.has_value())
				metadata.Settings = std::move(*defaults);
			else if (defaults.error().GetCode() != ErrorCode::InvalidArgument) // InvalidArgument: an importer without settings
				return std::unexpected(std::move(defaults).error());
			return SerializeAssetMetadata(metadata);
		}

		// The asset scan fixes of the selected diagnostics (AssetRegistry::PlanFix on the validator's scan), each as an asset
		// command: a fresh handle written into the copy's .meta, an orphan .meta moved to the trash, a .meta renamed to its
		// source's spelling, a .meta rewritten for the importer that takes its source.
		static Status FixAssets(EditorContext& editor, const std::optional<AssetRegistry>& scanned, const std::vector<const CollectedDiagnostic*>& selected)
		{
			for (const CollectedDiagnostic* collected : selected)
			{
				if (!collected->Scan.has_value())
					continue;
				ENGINE_ASSERT(scanned.has_value(), "An asset scan fix needs the validator's scan");
				const AssetHandle fresh = collected->Scan->Code == AssetDuplicateHandleCode ? editor.GetIdGenerator().Next() : AssetHandle();
				ENGINE_TRY_ASSIGN(const AssetScanFix fix, scanned->PlanFix(*collected->Scan, fresh));
				switch (fix.Kind)
				{
					case AssetScanFixKind::AssignNewHandle:
					{
						ENGINE_TRY_ASSIGN(Scope<AssetEditCommand> command,
							AssetEditCommand::CreateForWrite(editor, fix.MetaPath, AsBytes(fix.NewMetaText), std::string(FixLabel)));
						ENGINE_TRY(editor.Execute(std::move(command)));
						break;
					}
					case AssetScanFixKind::TrashMeta:
					{
						ENGINE_TRY_ASSIGN(const VfsPath trash, MakeTrashDirectory(editor, collected->Scan->Asset));
						ENGINE_TRY_ASSIGN(VfsPath destination, trash.Join(fix.MetaPath.GetPath()));
						std::vector<AssetFileMove> moves = { { .From = fix.MetaPath, .To = std::move(destination) } };
						ENGINE_TRY(editor.Execute(CreateScope<AssetMoveCommand>(std::string(FixLabel), std::move(moves))));
						break;
					}
					case AssetScanFixKind::RenameMetaToSourceCase:
					{
						std::vector<AssetFileMove> moves = { { .From = fix.MetaPath, .To = fix.NewMetaPath } };
						ENGINE_TRY(editor.Execute(CreateScope<AssetMoveCommand>(std::string(FixLabel), std::move(moves))));
						break;
					}
					case AssetScanFixKind::RewriteImporter:
					{
						ENGINE_TRY_ASSIGN(const std::string text, CompleteRewrittenMeta(editor, fix.NewMetaText));
						ENGINE_TRY_ASSIGN(Scope<AssetEditCommand> command,
							AssetEditCommand::CreateForWrite(editor, fix.MetaPath, AsBytes(text), std::string(FixLabel)));
						ENGINE_TRY(editor.Execute(std::move(command)));
						break;
					}
				}
			}
			return {};
		}

	}

	Result<ValidationReport> ProjectValidator::Validate(const EditorContext& context, ValidationScope scope)
	{
		ENGINE_TRY_ASSIGN(const Collection collection, Utils::CollectDiagnostics(context, scope));
		return Utils::MakeReport(collection.Diagnostics);
	}

	Result<FixReport> ProjectValidator::Fix(EditorContext& context, ValidationScope scope, const FixSelection& selection)
	{
		ENGINE_TRY_ASSIGN(const Collection collection, Utils::CollectDiagnostics(context, scope));
		const std::vector<CollectedDiagnostic>& diagnostics = collection.Diagnostics;

		const std::span<const std::string_view> codes = GetCodes();
		std::set<std::string> selectedIds;
		for (size_t index = 0; index < selection.IdsOrCodes.size(); ++index)
		{
			const std::string& item = selection.IdsOrCodes[index];
			const bool isCode = std::ranges::find(codes, std::string_view(item)) != codes.end();
			bool matched = false;
			for (const CollectedDiagnostic& collected : diagnostics)
			{
				if (collected.Diagnostic.Id == item || (isCode && collected.Diagnostic.Code == item))
				{
					selectedIds.insert(collected.Diagnostic.Id);
					matched = true;
				}
			}
			if (!matched && !isCode)
			{
				const std::string pointer = std::format("/fix/{}", index);
				ErrorLocation location;
				location.JsonPointer = pointer;
				ErrorIssue issue;
				issue.JsonPointer = pointer;
				issue.Message = std::format("'{}' is neither the id of a current diagnostic nor a validator code", item);
				issue.Hint = "validate again for the current ids";
				return std::unexpected(Error(ErrorCode::InvalidArgument, issue.Message)
						.WithHint("validate again for the current ids; the codes are listed in the generated reference")
						.WithLocation(std::move(location))
						.WithIssue(std::move(issue)));
			}
		}

		std::vector<const CollectedDiagnostic*> selected;
		for (const CollectedDiagnostic& collected : diagnostics)
		{
			if (collected.Diagnostic.AutoFixable && (selection.All || selectedIds.contains(collected.Diagnostic.Id)))
				selected.push_back(&collected);
		}
		if (selected.empty())
		{
			FixReport unchanged;
			unchanged.After = Utils::MakeReport(diagnostics);
			return unchanged;
		}

		EditorTransaction transaction(context, std::string(FixLabel));
		const std::optional<VfsPath>& addressed = context.GetScenePath();
		Status applied = Utils::FixOpenScene(context, selected,
			Utils::FindWorldsOf(collection.IslandWorlds.get(), addressed.has_value() ? addressed->GetPath() : std::string_view()));
		if (applied)
			applied = Utils::FixSettings(context, selected);
		if (applied)
			applied = Utils::FixAssets(context, collection.Scanned, selected);
		if (!applied)
		{
			Error error = std::move(applied).error();
			const Status rolledBack = transaction.Rollback();
			if (!rolledBack)
				error = Error(error).WithContext(std::format("rolling the fixes back failed too: {}", rolledBack.error().ToString()));
			return std::unexpected(std::move(error));
		}

		FixReport fixed;
		fixed.UndoIndex = transaction.Commit();
		for (const CollectedDiagnostic* collected : selected)
			fixed.Fixed.push_back(collected->Diagnostic.Id);
		// The asset manager's registry follows the fixed files at once: its scan diagnostics gate play and export (§7.2).
		const bool fixedAssets = std::ranges::any_of(selected, [](const CollectedDiagnostic* collected)
		{
			return collected->Scan.has_value();
		});
		if (fixedAssets && context.GetAssets().HasProject())
		{
			if (Result<AssetRefreshReport> refreshed = context.GetAssets().Refresh(); !refreshed.has_value())
				ENGINE_WARN("Project validator: refreshing the assets after the fixes failed: {}", refreshed.error().ToString());
		}
		ENGINE_TRY_ASSIGN(fixed.After, Validate(context, scope));
		return fixed;
	}

	std::string ProjectValidator::MakeDiagnosticId(std::string_view code, std::string_view file, std::string_view entity, std::string_view component,
		std::string_view field, std::string_view subject)
	{
		const std::string key = std::format("{}|{}|{}|{}|{}|{}", code, file, entity, component, field, subject);
		const std::string digest = std::format("{:016x}", XXH64(key));
		return std::format("{}-{}", code, std::string_view(digest).substr(0, 12));
	}

	std::span<const std::string_view> ProjectValidator::GetCodes()
	{
		return ValidatorCodes;
	}

	std::span<const ValidationCodeInfo> ProjectValidator::GetCodeInfos()
	{
		return ValidatorCodeInfos;
	}

	std::span<const std::string_view> ProjectValidator::GetRetiredCodes()
	{
		return RetiredCodes;
	}

	std::string_view ProjectValidator::MapLoadCode(std::string_view loadCode)
	{
		// ADR 0006 decision 35. SCENE_INVALID_COMPONENT has no single validator code: the validator runs its own registry
		// checks for the COMPONENT_* codes instead of splitting it by cause.
		if (loadCode == SceneDuplicateIdCode)
			return EntityDuplicateIdCode;
		if (loadCode == SceneDanglingParentCode || loadCode == SceneParentCycleCode)
			return SceneInvalidHierarchyCode;
		if (loadCode == SceneDuplicateUniqueComponentCode)
			return SceneDuplicateUniqueComponentCode;
		if (loadCode == SceneNonCanonicalOrderCode)
			return SceneNonCanonicalOrderCode;
		if (loadCode == SceneInconsistentPrefabLinkCode)
			return SceneInconsistentPrefabLinkCode;
		return {};
	}

	std::string_view ProjectValidator::MapScriptFieldLoadCode(std::string_view loadCode, std::string_view jsonPointer)
	{
		// "/Entities/<i>/Components/Script/Scripts/<s>/Fields/<name>[/...]": a value of a slot of an entity's own Script
		// component. An override's value (".../Components/Prefab/Overrides/<k>/Value/...") is not one: the member it applies
		// to reports it.
		if (!Utils::ParseScriptFieldPointer(jsonPointer).has_value())
			return {};
		if (loadCode == VariantUnresolvedCode)
			return ScriptUnknownOverrideCode;
		if (loadCode == VariantSchemaMismatchCode)
			return ScriptFieldMismatchCode;
		return {};
	}

	Result<std::vector<LoadDiagnostic>> ProjectValidator::FindScriptFieldProblems(const EditorContext& context, const VfsPath& path)
	{
		if (!context.HasProject())
			return MakeError(ErrorCode::InvalidState, "no project open; call project.create or project.open");
		ENGINE_TRY_ASSIGN(const Ref<const ScriptFieldSchemaSource> schemas, context.GetScriptSchemaSnapshot());
		LoadOptions options;
		options.Mode = LoadMode::Strict;
		options.Schemas = schemas.get();
		options.SourcePath = std::string(path.GetPath());
		LoadReport report;
		Status loaded;
		if (path.GetExtension() == ".prefab")
		{
			if (Result<Prefab> prefab = Prefab::LoadFromFile(context.GetVfs(), path, context.GetTypeRegistry(), options, report); !prefab)
				loaded = std::unexpected(std::move(prefab).error());
		}
		else
		{
			UUIDGenerator scratchIds = UUIDGenerator::CreateDeterministic(0);
			const Scope<Scene> scratch = Scene::Create({ .Name = std::string(path.GetStem()), .Seed = 0, .Registry = &context.GetTypeRegistry(), .IdGenerator = &scratchIds, .Runtime = false });
			loaded = SceneSerializer::LoadFromFile(*scratch, context.GetVfs(), path, options, report);
		}
		std::vector<LoadDiagnostic> problems;
		if (!loaded)
			return problems;
		// The document, read once a diagnostic maps, for the script of the entity each one locates.
		std::optional<Json> document;
		for (LoadDiagnostic& diagnostic : report.Diagnostics)
		{
			const std::string_view code = MapScriptFieldLoadCode(diagnostic.Code, diagnostic.JsonPointer);
			if (code.empty())
				continue;
			if (!document.has_value())
			{
				const Result<std::string> text = context.GetVfs().ReadText(path);
				document = text.has_value() ? JsonReader::Parse(*text).value_or(Json()) : Json();
				// The load's pointers name the migrated document, so the file is migrated the same way first: a file still at
				// Script version 1 holds one script where version 2 holds a list of slots. A file the migration refuses (it
				// changed since the load) names no entity's script.
				LoadReport migration;
				const DocumentKind kind = path.GetExtension() == ".prefab" ? DocumentKind::Prefab : DocumentKind::Scene;
				if (document->is_object() && !Migrations::UpgradeDocument(*document, kind, context.GetTypeRegistry(), migration))
					document = Json();
			}
			// Validate checks only the values of a registered Behaviour whose fields load: a missing or mistyped script, one
			// that fails to import or a Module leaves every value unresolved, and validate reports the script instead
			// (CheckSceneScripts), so neither code is named here.
			const std::optional<Utils::ScriptFieldPointer> entity = Utils::ParseScriptFieldPointer(diagnostic.JsonPointer);
			if (!entity.has_value() || !Utils::HasDeclaredScriptFields(context, Utils::FindEntityScriptHandle(*document, entity->Entity, entity->Slot)))
				continue;
			diagnostic.Code = std::string(code);
			problems.push_back(std::move(diagnostic));
		}
		return problems;
	}

	Result<std::vector<ProjectDiagnostic>> ProjectValidator::CheckTestSuites(const EditorContext& context)
	{
		if (!context.HasProject())
			return MakeError(ErrorCode::InvalidState, "no project open; call project.create or project.open");
		std::vector<CollectedDiagnostic> collected;
		Utils::CheckTestSuiteSettings(context, collected);
		std::vector<ProjectDiagnostic> diagnostics;
		diagnostics.reserve(collected.size());
		for (CollectedDiagnostic& entry : collected)
			diagnostics.push_back(std::move(entry.Diagnostic));
		return diagnostics;
	}

	void RegisterProjectValidatorTypes(TypeRegistry& registry)
	{
		registry.Enum<ValidationScope>("ValidationScope", "What project.validate checks.")
			.Entry(ValidationScope::Project, "Project", "The settings and every scene file under Assets/ (each open scene as it is in memory).")
			.Entry(ValidationScope::Scene, "Scene", "The scene the request addresses only (the active scene without a scene target).");

		registry.Struct<ProjectDiagnostic>("ProjectDiagnostic", "One problem the project validator found (§13.7).")
			.Field("id", &ProjectDiagnostic::Id, "Stable id of the problem: the code and 12 hex digits of its location; project.validate {fix} selects by it.")
			.Field("severity", &ProjectDiagnostic::Severity, "Warning or Error.")
			.Field("code", &ProjectDiagnostic::Code, "The diagnostic code, such as \"SCENE_MULTIPLE_PRIMARY_CAMERAS\".")
			.Field("message", &ProjectDiagnostic::Message, "What is wrong.")
			.Field("entity", &ProjectDiagnostic::Entity, "The entity's id (16 hex digits); empty when the problem is not about one entity.")
			.Field("component", &ProjectDiagnostic::Component, "The component's registry name; empty when none.")
			.Field("field", &ProjectDiagnostic::Field, "The field or setting; empty when none.")
			.Field("asset", &ProjectDiagnostic::Asset, "The asset handle; empty when none.")
			.Field("file", &ProjectDiagnostic::File, "The project-relative file; empty for an unsaved scene.")
			.Field("line", &ProjectDiagnostic::Line, "The 1-based line in a text file; 0 when none.")
			.Field("hint", &ProjectDiagnostic::Hint, "How to fix it.")
			.Field("autoFixable", &ProjectDiagnostic::AutoFixable, "Whether project.validate {fix} can fix it.");
	}

}
