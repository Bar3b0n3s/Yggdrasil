#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Renderer/RenderStaticSet.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

// The world context of the editor's scene view (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G;
// Architecture §12.1): the scenes a world and its SubScene anchors relate to the scene a view shows, drawn read-only around
// it. With the world's tab active every anchor's island draws in place; with an island's tab active the world and its other
// islands draw around it, placed by the inverse of the first anchor naming the island. Edit scenes only: a play session's
// scene holds its islands itself.
//
// The interface phase 9's later landers extend at their merges (ADR 0060's phase 9 ledger): M49 added each context scene's
// foliage items at its placement in AppendRenderContext, beside its mesh items (salted as its other items); M52 gives the context scenes' extraction and
// their static sets its layer list, through the request AppendRenderContext extracts them with. A RenderSnapshot member the
// merge needs is a ledger amendment.

namespace Engine {

	class Scene;
	struct RenderExtractionRequest;
	struct RenderSnapshot;

	// One scene drawn around a view's own.
	struct RenderContextScene
	{
		const Scene* Source = nullptr;         // the context scene, its world matrices current (the caller's); outlives the call
		glm::mat4 Placement = glm::mat4(1.0f); // from the context scene's world space into the view scene's
		UUID PickAs{};                         // what a pick of its items selects (the anchor, in the world's tab); invalid: nothing
		UUID Salt{};                           // valid: its items' entities become DeriveSubSceneEntityID(Salt, entity), so two placements stay apart
		bool LendsSettings = false;            // the world in an island's tab: its scene settings where the view's scene has none
		// Entities of Source whose items are left out with their subtrees' (the Proxies of the anchors whose islands the context
		// draws, as Play disables them while their islands are loaded), in canonical order of the anchors.
		std::vector<UUID> Hidden{};
	};

	// The context of a view of the world scene's island or of the world itself (`activeIsWorld`), `world`'s world matrices
	// current. The world's tab: each effectively enabled anchor of `world` with a Scene, in canonical order, its island at the
	// anchor's world matrix, picked and salted as the anchor. An island's tab, `activeAsset` its scene asset: when an effectively
	// enabled anchor of `world` names it (the first in canonical order), the world at that anchor's inverse world matrix, lending
	// its settings, salted as that anchor, the Proxies of that anchor and of every other drawn anchor hidden, then every other
	// such anchor's island that is not `activeAsset`, relative to it, none of them pickable; nothing otherwise. `findIsland`
	// gives an island's scene by its asset, null when it has none to draw (the world's own asset, a nested SubScene, is never
	// asked for). Pure but for `findIsland`.
	[[nodiscard]] std::vector<RenderContextScene> PlanRenderContext(const Scene& world, AssetHandle worldAsset, bool activeIsWorld, AssetHandle activeAsset,
		const std::function<const Scene*(AssetHandle)>& findIsland);

	// A static cell of the context that the view's static set holds by reference, which keeps its scene's entities, with what a
	// pick of one of its items selects.
	struct RenderContextCell
	{
		Ref<const RenderStaticCell> Cell{};
		UUID PickAs{}; // its scene's PickAs: invalid for nothing
	};

	// What AppendRenderContext added.
	struct RenderContextResult
	{
		// The context's static cells joined by reference (ResolveRenderContextPick reads them, once per pick), in the order they
		// joined. No two hold one entity, and none holds an entity of the view's scene, so an entity a static pick names belongs
		// to one scene. Lookup only.
		std::vector<RenderContextCell> Cells{};
		uint32_t Items = 0; // the mesh and terrain items the context added, those of its static cells included
	};

	// What AppendRenderContext keeps between a view's extractions (the review of W50.2, finding 7): which of the context's static
	// cells join by reference, decided again only when the view's scene or a context scene changes (its revision: an edit of a
	// context scene can move a static entity into a hidden subtree without changing a cell; the review of W50.3, finding 3), or
	// when the view's or a context scene's static cells, a placement's identity or the hidden roots change. It holds every cell
	// it decided for, so no cell's object is reused while the decisions name it. One a view; empty to start.
	struct RenderContextCache
	{
		const Scene* ViewScene = nullptr; // identity only; never dereferenced
		uint64_t ViewRevision = 0;
		std::vector<Ref<const RenderStaticCell>> Considered{}; // the view's cells, then each context scene's, in visiting order
		std::vector<uint64_t> Shape{};                         // per context scene: its revision, the identity placement, the cells and hidden counts
		std::vector<UUID> Hidden{};                            // every context scene's hidden roots, in plan order
		std::vector<uint8_t> ByReference{};                    // per context cell visited: 1 when it joins by reference
	};

	// Each context scene extracted with `request` (the view's, without its selection) and its mesh and terrain items added to
	// `view`, the snapshot of `viewScene`, at its placement, but for its Hidden subtrees': dynamic items copied with the
	// placement applied, the scene's PickAs as their pick (one PickTable entry an anchor, the view's own when it holds one) or
	// none, and salted entities. Its static cells join the view's static set by reference (the renderer keys a cell by its
	// object) under the identity placement when the cell holds no hidden item, no entity of `viewScene` and no entity of a cell
	// joined before it (ids are unique only within a scene: a scene saved as a copy keeps its ids); a cell already in the set is
	// not added twice. Every other cell is copied as dynamic items, as above. Never its point and spot lights, cameras, texts,
	// UI, sprites, tilemaps, particles, probes, icons or annotations. A scene that lends its settings gives the view its
	// Environment, PostProcess, Fog, Sky and Wind, each where `viewScene` has no effectively enabled component of the kind, its
	// directional lights where it has no DirectionalLight, and its Waters unless it has its own Ocean (an effectively enabled
	// Water whose Shape is Ocean, which placement leaves out of an island, decision 3D): placed (the lights, the moon and the
	// wind turned, the environment's rotation turned by the placement's yaw, the fog's base raised by its height), salted and
	// not pickable. The merged static set lists the view's cells, then the context's, so it is in no one key order, and its
	// Version combines its cells' (change detection only). A context scene that does not extract is left out. `cache` (none:
	// decided afresh) keeps the static decisions between extractions of one view. Main thread.
	[[nodiscard]] RenderContextResult AppendRenderContext(RenderSnapshot& view, const Scene& viewScene, std::span<const RenderContextScene> scenes,
		const RenderExtractionRequest& request, RenderContextCache* cache = nullptr);

	// What a static pick of `entity` in an image whose context joined `cells` selects: the PickAs of the cell that holds it
	// (invalid: nothing), or none when no context cell holds it (an entity of the view's own scene).
	[[nodiscard]] std::optional<UUID> ResolveRenderContextPick(std::span<const RenderContextCell> cells, UUID entity);

}
