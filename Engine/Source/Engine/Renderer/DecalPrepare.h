#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Renderer/LightClusters.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Shared/DecalConstants.h"

#include <glm/glm.hpp>

#include <compare>
#include <cstdint>
#include <span>
#include <vector>

// The decals' preparation on the CPU (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3E): which of a view's
// decals (RenderSnapshot::Decals) it draws, in which order and with which of the decal texture arrays' layers, and the
// constants, records and bounds the Decals pass and the surface functions read (Shared/DecalConstants.h). The scene renderer
// runs it once per decal-drawing view (the main view, each texture view's child renderer and the editor's views of the world
// context; mirrors, probe captures and the water take none) and resolves each kept material's layer through its
// GpuResourceCache (GetDecalLayer). Pure, thread-safe and deterministic: the same decals, camera and history give the same
// selection in every configuration.
//
// SelectDecals, in order:
//   1. a decal draws when its LayerMask meets the camera's, its box (World over the unit box [-0.5, 0.5]^3) is not outside
//      the view (IsOutsideView, Renderer/RenderPrepare.h), its World is finite and invertible and its Opacity above 0; the
//      others are culled;
//   2. its importance is its box's bounding radius over its distance from the camera's position to that sphere, at least 1 m
//      (as a light's, CullLights); past `cap` drawn decals, those whose key (entity and serial) the view's previous selection
//      kept (`previousKept`, sorted) rank with their importance times DecalHysteresis, and the most important `cap` stay (ties
//      by key); the rest are dropped;
//   3. by descending plain importance (ties by key), each new material takes the next of MaxDecalMaterials places; the decals
//      of the materials past them are dropped too (MaterialDropped);
//   4. the kept ones are ordered by SortOrder, then entity, then serial (then snapshot index), the order they blend in.

namespace Engine {

	// A decal's identity across a view's renders: its entity and its placement's serial (0 for a Decal).
	struct DecalKey
	{
		UUID Entity{};
		uint64_t Serial = 0;

		auto operator<=>(const DecalKey&) const = default;
	};

	// ADR 0044's light hysteresis, for decals: a decal the previous render kept ranks with its importance times this factor.
	inline constexpr float DecalHysteresis = 1.25f;

	// One view's selection (SelectDecals).
	struct DecalSelection
	{
		std::vector<uint32_t> Kept{};          // indices into the decals, in blend order
		std::vector<uint32_t> MaterialSlots{}; // one per Kept entry: its material's index in Materials
		std::vector<AssetHandle> Materials{};  // the kept decals' materials, at most MaxDecalMaterials, in the order they took places
		std::vector<DecalKey> KeptKeys{};      // the kept decals' keys, sorted: the next render's `previousKept`
		uint32_t Culled = 0;                   // outside the camera's layers or the view, not invertible, or of opacity 0
		uint32_t Dropped = 0;                  // past the cap
		uint32_t MaterialDropped = 0;          // of a material past MaxDecalMaterials
	};

	// The selection of `decals` for `camera` (the file comment's steps), at most `cap` (MaxDecalsPerView by default) kept. Pure.
	[[nodiscard]] DecalSelection SelectDecals(std::span<const DecalItem> decals, const CameraData& camera, uint32_t cap = MaxDecalsPerView,
		std::span<const DecalKey> previousKept = {});

	// What a decal's record takes from its material (the factors the layer fill leaves out): its emissive factor, its normal
	// map's scale and, for a Mask material, its alpha cutoff (0 blends by alpha).
	struct DecalMaterialFactors
	{
		glm::vec3 EmissiveFactor = glm::vec3(0.0f);
		float NormalScale = 1.0f;
		float AlphaCutoff = 0.0f;
		// Whether the material has a normal map of its own (GpuMaterial's MaterialFlagNormalMap, ADR 0067 item 7): without
		// one the record blends no normal, so the surface keeps its exact normal rather than the layer's 0.5 texel's.
		bool HasNormalMap = true;
	};

	// The record of `decal` drawn from the layer `layer` with its material's `factors` (Shared/DecalConstants.h): its World's
	// inverse, its box's +Y normalized, its Opacity, the cosines of its angle fades (DetMath) and its distances, its Affect.
	// Pure.
	[[nodiscard]] DecalRecord MakeDecalRecord(const DecalItem& decal, uint32_t layer, const DecalMaterialFactors& factors);

	// The view-space bounds of `decal` under `view` (CameraData::View): its box's bounding sphere and the box around its eight
	// corners. Pure.
	[[nodiscard]] DecalBounds MakeDecalBounds(const DecalItem& decal, const glm::mat4& view);

	// The view's DecalConstants: `grid` (ComputeLightClusterGrid with MaxDecalsPerView) with Grid.w the mask words for `kept`
	// decals (0 when none), the slicing as the light clusters', and Counts (`kept`, `layers`). Pure.
	[[nodiscard]] DecalConstants MakeDecalConstants(const LightClusterGrid& grid, uint32_t kept, uint32_t layers);

}
