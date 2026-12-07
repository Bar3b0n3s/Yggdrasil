#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace Engine {

	class AssetManager;
	class Physics2DSystem;
	class PhysicsSystem;
	class Scene;
	struct NavigationDebugDrawLog;

	// Asset-dependent view overlays (§8.13), after ExtractRenderSnapshot/PlaySession::ExtractView. Main thread.
	// Uses snapshot.Flags, Annotations, SelectedEntities and Alpha; does not alter scene, editor selection or options.
	// Appends label text (name plus first six UUID hex digits), transformed mesh AABBs and unit RGB world axes to
	// AnnotationDraw (never the view's ordinary DebugDraw, which data views leave out), plus procedural icon records. Colliders use BuildColliderDebugDraw with options.Alpha = snapshot.Alpha,
	// physics for play (null in edit), then AppendColliderDebugDraw. No camera -> no world overlays.
	// Canonical entity order; labels skip disabled/pending-destruction entities and positions behind the camera.
	// Selected uses SelectedEntities; Explicit uses LabelEntities; unknown UUIDs are ignored. All labels eligible entities.
	// Label mode does not filter bounds/axes/colliders; those flags independently apply to eligible entities.
	// InvalidArgument: invalid snapshot alpha/annotation values. Build first, then append, so failure is atomic.
	// Repeated calls intentionally append again: the host calls once for each freshly extracted snapshot.
	// M37 (Docs/Decisions/0054-m37-joints.md decision 11): with Colliders, the joints follow the colliders (BuildJointDebugDraw
	// with `physics`: in force where the bodies hold them, otherwise where their components place them).
	// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 28, stream P3): with Colliders, the 2D colliders follow the 3D
	// ones (BuildCollider2DDebugDraw with `physics2D`, the session's Physics2DSystem for play, null in edit). Both hosts pass
	// it for a play scene: the editor's views (EditorHostViewports) and viewport.screenshot (ScreenshotMethods.cpp's one
	// argument, granted by the ledger amendment on main of 2026-11-02); a host that passed none would draw a play scene's 2D
	// colliders as an edit scene's, Dynamic bodies awake and asleep alike. Where the view's icons are on, a Light2D shows the
	// PointLight icon in its Color (decision 20, stream L).
	// M30 (Docs/Decisions/0045-m30-navigation.md decision 12): with Navigation, the scene's baked navigation mesh follows the
	// colliders as polygon edges (AppendNavigationDebugDraw, Scene/NavigationDebugDraw.h), in edit and play alike; a host
	// that draws a view every frame passes its `navigationLog`, so the lines a large mesh loses to the list's cap are logged
	// once (ADR 0079 decision 1, item 1(b)).
	// M22 (C22.1, Docs/Decisions/0033-m22-contract.md decision 9): the UI elements' bounds and labels go to snapshot.Ui's
	// annotations in scene pixels (AppendUiRenderAnnotations, Scene/UiExtraction.h), whether or not the view has a camera.
	[[nodiscard]] Status AppendRenderAnnotations(const Scene& scene, AssetManager& assets, const PhysicsLayerTable& layers,
		const PhysicsSystem* physics, RenderSnapshot& snapshot, const Physics2DSystem* physics2D = nullptr, NavigationDebugDrawLog* navigationLog = nullptr);

	inline constexpr std::string_view RenderNoLightingCode = "RENDER_NO_LIGHTING";

	struct RenderSceneValidation
	{
		bool NoLighting = false;
		uint32_t ShadowedSpotLights = 0;  // global scene count, not view-dependent atlas allocation
		uint32_t ShadowedPointLights = 0; // the same for point lights (M23), not the view's point-shadow plan
	};

	// Main-thread read-only scene/CPU asset scan. Uses the existing synchronous CPU AssetManager lookup, which may
	// load, cook or wait for CPU assets; never waits for GPU or steps physics. NoLighting only when a visible enabled
	// non-null mesh has at least one material without potential emission and there is neither an enabled light with positive finite radiance
	// (local lights also positive range) nor ambient environment illumination. Effective environment uses the first
	// enabled Environment or default RenderEnvironment: positive intensity and either a loaded map with a positive SH
	// DC term or, when no usable map exists, the effective positive fallback color. Missing maps use the renderer fallback.
	// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): an enabled Sky of positive Intensity illuminates too.
	// Empty/text-only scenes and scenes whose every visible submesh has potential emission do not warn. Potential
	// emission means max(Emissive * EmissiveStrength)>0; conservatively do not inspect texture texels. Emission never
	// illuminates another nonemissive material. All current materials are PBR; no new Unlit field is assumed. Resolve missing
	// meshes/materials via the renderer's CPU placeholders. ShadowedSpotLights counts enabled finite contributing spots
	// with CastShadows, regardless of camera visibility, and ShadowedPointLights the point lights alike (M23). Parent
	// ProjectValidator maps NoLighting, spot count>8 and point count>4 to RENDER_NO_LIGHTING/RENDER_SPOT_SHADOW_BUDGET/
	// RENDER_POINT_SHADOW_BUDGET: Warning, AutoFixable=false, one stable scene-file diagnostic each.
	// Run identically for the open scene and scratch-loaded project scenes. Separate asset errors remain unchanged.
	// InvalidArgument for nonfinite material/environment values that prevent illumination classification; malformed
	// light values do not contribute, matching CullLights. Missing assets use placeholders, not a helper failure.
	// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md, the W52.1 review's finding 2): `renderLayers`, the
	// project's RenderLayers.Layers, the list the scene's views extract with (RenderExtractionRequest::RenderLayers), so a
	// layered scene's static cache keeps its list and rebuilds nothing; empty for a scene no view extracts (the tests).
	[[nodiscard]] Result<RenderSceneValidation> EvaluateRenderSceneValidation(const Scene& scene, AssetManager& assets,
		std::span<const std::string> renderLayers = {});

}
