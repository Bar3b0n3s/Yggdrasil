#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

// The render static set (M43, Docs/Decisions/0061-m43-static-scenery.md decision 3; Architecture §8.2, §8.3): the meshes of a
// scene's effectively static entities (Scene/Components/StaticComponent.h), kept by the scene's RenderStaticCache between
// frames and handed to every view through RenderSnapshot::StaticSet, so extraction does not visit them and the renderer
// prepares them once per cell version. A snapshot header (Scripts/ModuleRules.json's SnapshotHeaders): Core, Asset, glm and
// the standard library only, so Scene includes it without reaching the GPU. M49 (Docs/Decisions/0068-m49-scatter.md decision
// 3F): the renderer builds the scatter's cells of this type too (Renderer/RenderFoliage.h), one per Foliage layer and 32 m
// square of the terrain's local plane, their Key that local square and every PickTable entry the Foliage's entity, and
// prepares and draws them with the static set's. M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision
// 3C; after M49) added the cell's LayerMask after Dissolving (a foliage cell's is its Foliage's render layer). M68
// (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C) added the items' precise translations after LayerMask: a
// cell stays anchored to the world (absolute World, never relative to a snapshot's Origin), since every renderer, view and
// frame shares it, and the renderer writes each item's GPU record cell-anchored from its precise translation.

namespace Engine {

	// The side of a static cell, in metres: an engine constant, not a project setting (ADR 0061 decision 4).
	inline constexpr float StaticCellSize = 32.0f;

	// The pick ids of static records start here (2^31): a static record's id is StaticPickIdBase plus its index in the static
	// record buffer, which is its cell's first record there plus its index in the cell (GpuResourceCache::AcquireStaticRecords;
	// AsyncPicker resolves it against the cell's PickTable), so the records never change with the frame's dynamic items, whose
	// ids stay dense from 1 in snapshot order.
	inline constexpr uint32_t StaticPickIdBase = 0x80000000u;

	// One cell of the static set: the items whose world origin lies in the XZ square Key * StaticCellSize to (Key + 1) *
	// StaticCellSize, in canonical order of their entities. Immutable once published: a change makes a new cell with a new
	// Version (copy on write). Version is unique only within one scene's set and serves change detection within it (the
	// edit scene and its play copy hand out the same versions); a renderer keys what it prepared from a cell by the cell
	// object, the Ref<const RenderStaticCell> it holds while the preparation is cached, and its meshes' and materials' mirror
	// versions (an asset reload rebuilds no cell). The renderer derives the cell's bounds from its items' meshes, so a large
	// item enlarges its cell (a loose grid).
	struct RenderStaticCell
	{
		glm::ivec2 Key = glm::ivec2(0);
		uint64_t Version = 0;
		// Each static entity's MeshRenderer that is Visible with a Mesh, at its current world matrix (no interpolation, so
		// PreviousWorld stays empty: a static record's previous matrix is its matrix), its MaterialParameters resolved; never
		// skinned (SkinnedMesh), mirrored glass (PlanarReflection) or scrolling (MaterialParameters.UVScroll non-zero): those
		// stay in RenderSnapshot::Meshes. An item whose mesh morphs by its default weights is here, since extraction never
		// reads a mesh, and draws undeformed (the renderer reports it once). PickId is 0: the renderer assigns static pick ids
		// (StaticPickIdBase).
		std::vector<MeshDrawItem> Items{};
		// The entity of each item, by item index: what a static pick id resolves to.
		std::vector<UUID> PickTable{};
		// Whether any item dissolves (its Parameters.DissolveAmount above 0), computed once per cell, so a renderer that
		// looks up the dissolve noise only while something dissolves scans cells, not items.
		bool Dissolving = false;
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3C): the OR of its items' LayerMask,
		// computed once per cell as Dissolving is, so a view whose camera draws none of its layers skips the cell whole, and one
		// that draws all of them tests none of its items. Its default is the Default layer's, the OR of items that keep
		// MeshDrawItem's default mask (a cell built of them without the cache).
		uint32_t LayerMask = DefaultRenderLayerMask;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C): each item's precise absolute translation, by
		// item index (its entity's WorldTransformComponent::Translation), from which the renderer writes the item's record; the
		// items' World stays the absolute float matrix, which the prepared cells' boxes, centres and signatures take. Empty, a
		// cell built by hand: each item's translation is dvec3(World[3]).
		std::vector<glm::dvec3> Translations{};
	};

	// M68 (decision 3C): the precise absolute translation of item `index` of `cell` (Translations, or its World's translation
	// when the cell has none).
	[[nodiscard]] inline glm::dvec3 GetStaticItemTranslation(const RenderStaticCell& cell, size_t index)
	{
		return index < cell.Translations.size() ? cell.Translations[index] : glm::dvec3(glm::vec3(cell.Items[index].World[3]));
	}

	// M68 (decision 3C): the StaticCellSize cell of a precise translation, floor(translation / StaticCellSize) per axis (exact:
	// a division by a power of two), a non-finite coordinate in cell 0 and a huge one clamped to the int32 range: a Foliage
	// item's Cell (render extraction, and the editor's world context when it places one).
	[[nodiscard]] inline glm::ivec3 ComputeStaticCell(const glm::dvec3& translation)
	{
		const auto coordinate = [](double value) -> int32_t
		{
			if (!std::isfinite(value))
				return 0;
			const double cell = std::floor(value / static_cast<double>(StaticCellSize));
			constexpr double Lowest = static_cast<double>(std::numeric_limits<int32_t>::min());
			constexpr double Highest = static_cast<double>(std::numeric_limits<int32_t>::max());
			return static_cast<int32_t>(cell < Lowest ? Lowest : (cell > Highest ? Highest : cell));
		};
		return glm::ivec3(coordinate(translation.x), coordinate(translation.y), coordinate(translation.z));
	}

	// The static set of a scene: its cells in key order (x, then z), and a Version that moves whenever a cell is added,
	// removed or replaced: unique only within the scene, for change detection within it, as a cell's.
	struct RenderStaticSet
	{
		std::vector<Ref<const RenderStaticCell>> Cells{};
		uint64_t Version = 0;
	};

}
