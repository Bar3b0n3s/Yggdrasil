#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The golden scenes (Architecture §15.4): Projects/FeatureTest/Assets/Scenes/Golden/*.scene, kept from the committed
// scaffold Projects/FeatureTest/Scaffold/Golden.jsonl (§15.5), and the scenes of the golden scaffolds that
// Scaffold/Scaffolds.json lists with their GoldenDirectories (Scripts/Scaffold.py; M18 W18.2), rendered headless at 640x360
// with FXAA on and the fixed blue noise, through the same path as viewport.screenshot's game view (ViewportCapture). Frozen
// by the M8 contract (Docs/Decisions/0013-m8-decisions.md decision 14); the golden scaffolds' scenes joined the list in M18.

namespace Engine {

	class AssetManager;
	class Scene;

	namespace Test {

		class HeadlessGpuFixture;

		// One golden scene of a project.
		struct GoldenSceneEntry
		{
			std::string Name{};     // the file stem, unique among the project's golden scenes ("ShadowsNear")
			std::string Path{};     // project-relative, '/' separators ("Assets/Scenes/GoldenRendererII/ShadowsNear.scene")
			std::string Scaffold{}; // the scaffold that writes it ("Golden.jsonl" for the kept scenes)
		};

		// The golden tests' scene list of the project at `projectRoot` (Projects/FeatureTest for the golden tests), sorted
		// by name: every .scene directly in Assets/Scenes/Golden (Golden.jsonl's kept scenes) and every .scene below the
		// GoldenDirectories of each golden scaffold its Scaffold/Scaffolds.json lists (a directory that does not exist holds
		// none). Errors: those of reading the manifest (NotFound, Io), Parse or Validation (located) for a malformed one, and
		// Validation for a golden directory that is not "Assets/" followed by plain names (letters, digits, '_', '-', '.', not
		// starting with '.'); Validation naming both paths for two golden scenes with one name; the directory listings'.
		[[nodiscard]] Result<std::vector<GoldenSceneEntry>> ListGoldenScenes(const std::filesystem::path& projectRoot);

		struct GoldenSceneOptions
		{
			uint32_t Width = 640;
			uint32_t Height = 360;
			// Applied to the loaded scene after its transform update, before the extraction, with the project copy's asset
			// manager: the SkinnedPose golden poses its Animators there as the editor's animation preview does
			// (PoseAnimator, M23). It may write only runtime components: the render fails when the scene's serialization
			// changed, and on its error.
			std::function<Status(Scene&, AssetManager&)> PrepareScene{};
			// Applied to the extracted snapshot before it renders: the DebugDraw golden appends its primitives (scripts emit
			// them from M13), the Tonemappers golden selects each tonemapper.
			std::function<void(RenderSnapshot&)> EditSnapshot{};
			// Synchronously observes the final snapshot after EditSnapshot and real scene annotation assembly, before
			// capture. The const snapshot is borrowed only for this call.
			std::function<void(const RenderSnapshot&)> InspectSnapshot{};
			// The path (Scene::ResolveEntityPath) of the camera entity whose view renders, as viewport.screenshot's "camera"
			// does (RenderCameraSource::Entity); empty for the scene's primary camera. M47's Water goldens render one scene
			// through three cameras.
			std::string Camera{};
			// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3M): a far twin. A non-zero Offset (a multiple
			// of RenderOriginGrid on each axis, y 0, so the sky's light driving reads home's altitude) moves every root of the
			// loaded scene by it before anything else reads the scene (each root's float translation t becomes the float
			// nearest t + Offset, this option's own change, never a mutation), and sets the snapshot's AnchorOrigin to its
			// extracted Origin less Offset before EditSnapshot, so every world-anchored pattern falls where home's does while
			// every position runs at the far magnitude. With OffsetReference, the twin's same-run reference instead: each root
			// at float(t + Offset) - Offset (exact in float: the twin's own render-space value), rendered at home. A twin is
			// byte-identical to its reference (FarTwinImages).
			glm::dvec3 Offset{ 0.0 };
			bool OffsetReference = false;
		};

		// Renders the golden scene `name` of Projects/FeatureTest's scene list (ListGoldenScenes; "MaterialGrid" for
		// Golden/MaterialGrid.scene): a copy of Projects/FeatureTest in a temporary directory opened by an
		// EditorAssetManager over the engine resources, with an EnvironmentBaker on the fixture's device (the Studio and Sky
		// environments bake into memory) and the editor's generators; the scene's game view through its primary camera
		// (ExtractRenderSnapshot) captured by a ViewportCapture over SceneRendererPipelines. Every GPU object is released
		// before it returns. Errors: NotFound for a name that is not in the list; those of listing the golden scenes, the
		// project copy, the scene load, the extraction, annotations and the capture. Annotations use the copied project's
		// physics layers. Any scan/load error, Error-level asset diagnostic or scene mutation during capture fails the
		// render.
		[[nodiscard]] Result<Image> RenderGoldenScene(HeadlessGpuFixture& gpu, std::string_view name, const GoldenSceneOptions& options = {});

		// M68 (decision 3M): a far twin of the golden scene `name` at `offset` and its same-run reference (RenderGoldenScene
		// with Offset, without and with OffsetReference, each after `options`).
		struct FarTwinImages
		{
			Image Twin{};
			Image Reference{};
		};
		[[nodiscard]] Result<FarTwinImages> RenderFarTwin(HeadlessGpuFixture& gpu, std::string_view name, const glm::dvec3& offset, GoldenSceneOptions options = {});

		// Lays `images` (all of one size and format) out in a grid of `columns` columns, row by row: the Tonemappers golden
		// shows the four tonemappers in one image. Errors: InvalidArgument for no images, mixed sizes or formats, or zero
		// columns.
		[[nodiscard]] Result<Image> ComposeImageGrid(std::span<const Image> images, uint32_t columns);

	}

}
