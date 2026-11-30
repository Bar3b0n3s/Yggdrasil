#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Scene/RenderContextExtraction.h"
#include "Engine/Scene/SceneRaycast.h"

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

// The world context of the editor's Scene view (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G and its
// W50.2 record), resolved for the editor's host, which draws it, and for viewport.pick, which picks through it as a click does
// (the W50.2 review, finding 5; ledger cc6046af): the world EditorViewportOptions::WorldContext names, its anchors' islands, each
// from the open tab holding its file (with its unsaved edits) or else from its scene asset, planned by PlanRenderContext.

namespace Engine {

	class AssetManager;
	class EditorContext;
	class Scene;
	class UUIDGenerator;
	struct SceneData;

	// What PlanWorldContext found.
	struct WorldContextPlan
	{
		// The context names a scene asset of the open project (a stale or empty one does not: the context draws nothing).
		bool Active = false;
		std::vector<RenderContextScene> Scenes{};
		// The scene assets the plan asked `findScene` for (no open tab holds them): those the plan draws.
		std::set<AssetHandle> Loaded{};
	};

	// The context around `viewScene`, the active tab's scene of `editor` (an edit scene, never a play scene): with its file the
	// world's, every anchor's island; with its file an island the world names, the world and the other islands around it;
	// nothing otherwise. Each scene comes from the open tab holding its file, its world matrices brought up to date, else from
	// `findScene` (a scene made from the asset, null when it has none to draw). Main thread.
	[[nodiscard]] WorldContextPlan PlanWorldContext(EditorContext& editor, const Scene& viewScene, const std::function<const Scene*(AssetHandle)>& findScene);

	// A context item a ray hits (RaycastWorldContext): the hit in the view scene's space and what a click on it selects.
	struct WorldContextHit
	{
		SceneRaycastHit Hit{}; // its Entity the context scene's own entity
		UUID PickAs{};         // the anchor in the world's tab; invalid in an island's tab, where a click selects nothing
	};

	// The nearest item of the world context around `viewScene` (PlanWorldContext's, each scene not held open made from its asset
	// for this call alone) that `request`'s ray, in `viewScene`'s space, hits within its interval, the Proxies the context hides
	// passed through; none without a context or a hit. viewport.pick's view of the context, as a click on the Scene view picks
	// (the W50.2 review, finding 5). Main thread.
	[[nodiscard]] Result<std::optional<WorldContextHit>> RaycastWorldContext(EditorContext& editor, const Scene& viewScene, AssetManager& assets,
		const PhysicsLayerTable& layers, const SceneRaycastRequest& request);

	// A GPU-free scene made from the scene asset `data` (its document read in Repair mode with `ids`, never the editor's
	// generator), named `path`, its world matrices current; an error when its document does not load. Main thread.
	[[nodiscard]] Result<Scope<Scene>> MakeWorldContextScene(EditorContext& editor, const SceneData& data, const std::string& path, UUIDGenerator& ids);

}
