#pragma once

#include "Engine/Asset/Asset.h"
#include "Engine/Asset/AssetType.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Result.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Foliage instances (M49, Docs/Decisions/0068-m49-scatter.md decision 3A; Architecture §6.14): the instances of a terrain's
// scatter as an asset (AssetType::Foliage, format version 1). The Foliage component on the terrain's entity holds the layers
// (each layer's mesh, materials, draw distance, collider and placement rules, Scene/Components/FoliageComponent.h); this asset
// holds only where each layer's instances stand, as a terrain's heightfield holds only its samples. Its source file,
// `<name>.foliage`, is the 8-byte source header ("EFOL" then the uint32 version 1, little-endian) followed by the payload
// below, which FoliageImporter (version 1) cooks unchanged after its CookedHeader. Made by asset.create {type: "Foliage"} (an
// empty set) and by foliage.edit's first edit of a Foliage without one, and rewritten by foliage.edit
// (EditorCore/Foliage/FoliageEditing.h). Data only; it references no asset.
//   - Layers[k] holds the instances that the component's layer k draws and collides (identified by position, as a tilemap's
//     palette is: reordering the component's layers reassigns them).
//   - An instance stands in the terrain's local space: Position is its base (the mesh's origin), Rotation a unit quaternion
//     (x, y, z, w) as int16 snorm with w >= 0, Scale a uniform scale in (0, MaxFoliageScale].
//   - Canonical order: each layer's instances sorted by IsFoliageInstanceBefore (their FoliageCellSize cell along local X,
//     then Z, then their position and the rest of their bytes), so equal instance sets write equal bytes and a stroke through
//     foliage.edit is byte-identical to the same stroke made in the editor. The reader refuses a layer out of that order.

namespace Engine {

	// The most layers an asset (and a Foliage component) holds.
	inline constexpr uint32_t MaxFoliageLayers = 16;
	// The most instances an asset holds, all layers together.
	inline constexpr uint32_t MaxFoliageInstances = 262144;
	// The largest instance scale.
	inline constexpr float MaxFoliageScale = 100.0f;
	// The farthest an instance's coordinate may lie from the terrain's origin, in metres along each local axis: a terrain is
	// at most 100 km a side (MaxTerrainSize), and every cell key then fits an int32 with room to spare.
	inline constexpr float MaxFoliageCoordinate = 1000000.0f;
	// The side of a foliage cell in metres, along the terrain's local X and Z: the render static set's StaticCellSize, which
	// Renderer/RenderFoliage.cpp asserts equal, so the asset's order is the cells' order.
	inline constexpr float FoliageCellSize = 32.0f;
	// The snorm scale of a rotation component: component = value / FoliageRotationScale.
	inline constexpr float FoliageRotationScale = 32767.0f;
	// How far the decoded rotation's squared length may stray from 1: a unit quaternion's int16 rounding stays far inside it.
	inline constexpr double FoliageRotationTolerance = 1.0e-3;
	// The source file's magic, its first four bytes.
	inline constexpr std::array<char, 4> FoliageSourceMagic = { 'E', 'F', 'O', 'L' };

	// One instance, 24 bytes as the payload stores it.
	struct FoliageInstance
	{
		glm::vec3 Position{ 0.0f };                        // the base, in the terrain's local space, metres
		std::array<int16_t, 4> Rotation{ 0, 0, 0, 32767 }; // x, y, z, w as snorm; w >= 0 (identity by default)
		float Scale = 1.0f;                                // uniform, (0, MaxFoliageScale]

		bool operator==(const FoliageInstance&) const = default;
	};
	static_assert(sizeof(FoliageInstance) == 24, "FoliageInstance is the payload's 24-byte instance");

	// A loaded instance set (AssetType::Foliage). Plain data; immutable once loaded.
	struct FoliageData : Asset
	{
		static constexpr AssetType StaticType = AssetType::Foliage;
		// The cooked payload layout below and the source file's version (ADR 0060's phase 9 ledger: a new format at version 1).
		static constexpr uint16_t FormatVersion = 1;

		FoliageData()
			: Asset(StaticType)
		{
		}

		// Per layer, its instances in canonical order. At most MaxFoliageLayers layers and MaxFoliageInstances instances in all;
		// a layer may be empty.
		std::vector<std::vector<FoliageInstance>> Layers{};
	};

	// The cell of a local position: (floor(x / FoliageCellSize), floor(z / FoliageCellSize)), exact (a division by a power of
	// two in double). Asserts that both coordinates are within MaxFoliageCoordinate. Pure.
	[[nodiscard]] glm::ivec2 GetFoliageCell(glm::vec3 position);

	// The canonical order of instances: by cell (x, then z), then by Position's x, z and y, then Rotation and Scale, each float
	// compared by its IEEE order (-0 before +0), so any two distinct instances are ordered. Asserts finite positions. Pure.
	[[nodiscard]] bool IsFoliageInstanceBefore(const FoliageInstance& left, const FoliageInstance& right);

	// Sorts every layer into canonical order and drops trailing empty layers: the form foliage.edit writes, so equal instance
	// sets give equal bytes. Pure.
	void CanonicalizeFoliageData(FoliageData& foliage);

	// The instances of every layer together.
	[[nodiscard]] size_t CountFoliageInstances(const FoliageData& foliage);

	// M49 (W49.2; Docs/Decisions/0068-m49-scatter.md decision 3F): one cell's run of a layer's instances: the instances
	// [First, First + Count) of the layer, all in the cell Key (GetFoliageCell).
	struct FoliageCellRange
	{
		glm::ivec2 Key = glm::ivec2(0);
		uint32_t First = 0;
		uint32_t Count = 0;

		bool operator==(const FoliageCellRange&) const = default;
	};

	// Per layer of `foliage` (in canonical order, so each cell's instances are consecutive), its runs of one cell in key
	// order: what the renderers' foliage mirror buckets the instances by (GpuResourceCache::GetFoliage). Pure.
	[[nodiscard]] std::vector<std::vector<FoliageCellRange>> GetFoliageCellRanges(const FoliageData& foliage);

	// The int16 snorm of a rotation (normalized first, its sign flipped when w < 0, each component rounded to nearest). Pure.
	[[nodiscard]] std::array<int16_t, 4> EncodeFoliageRotation(const glm::dquat& rotation);

	// The unit quaternion of an instance's snorm rotation: the components over FoliageRotationScale, normalized in double.
	// Asserts a non-zero rotation. Pure; IEEE-exact operations and sqrt only, so physics and drawing decode it alike in every
	// configuration.
	[[nodiscard]] glm::dquat DecodeFoliageRotation(const std::array<int16_t, 4>& rotation);

	// An instance's matrix in its Foliage's space: T(Position) R(Rotation) S(Scale), the decoded rotation as a float quaternion,
	// formed as TransformSystem::ComputeLocalMatrix forms a Transform's (the rotation's columns times the uniform scale, the
	// position last), so an instance draws (Renderer/RenderFoliage.h) and collides (Scene/PhysicsComposition.h's
	// DescribeFoliageColliders, the foliage bodies of Scene/PhysicsSystemFoliage.cpp) bit for bit as a child entity with that
	// Transform would. Pure.
	[[nodiscard]] glm::mat4 GetFoliageInstanceMatrix(const FoliageInstance& instance);

	// The invariants every producer guarantees and every reader re-checks on untrusted data: at most MaxFoliageLayers layers and
	// MaxFoliageInstances instances; every Position finite and within MaxFoliageCoordinate; every Rotation's w >= 0 and its
	// squared length within FoliageRotationTolerance of 1; every Scale finite in (0, MaxFoliageScale]; each layer in canonical
	// order (equal neighbours allowed). Pure. Errors: Validation naming the layer, the instance and the violation.
	[[nodiscard]] Status ValidateFoliageData(const FoliageData& foliage);

	// The payload (FormatVersion 1), little-endian: uint32 LayerCount; LayerCount x { uint32 Count; Count x { f32x3 Position;
	// i16x4 Rotation; f32 Scale; } }. Asserts ValidateFoliageData. Pure; equal instance sets give equal bytes in every
	// configuration.
	[[nodiscard]] Buffer SerializeFoliagePayload(const FoliageData& foliage);

	// Reads a payload written by SerializeFoliagePayload, checking each count against its limit and the bytes left before
	// anything is allocated, then ValidateFoliageData. Never asserts on data (fuzzed: the fuzz target FoliageData,
	// "FoliageData: 10,000 seeded mutations of a payload and of a source file never crash"). Errors: Parse for truncation, a
	// count past its limit or trailing bytes; Validation from ValidateFoliageData.
	[[nodiscard]] Result<FoliageData> DeserializeFoliagePayload(std::span<const std::byte> payload);

	// The source file of `foliage`: the source header (FoliageSourceMagic, then uint32 FormatVersion) followed by
	// SerializeFoliagePayload. What asset.create and foliage.edit write. Asserts ValidateFoliageData.
	[[nodiscard]] Buffer WriteFoliageSource(const FoliageData& foliage);

	// Reads a source file (the importer's input, external input): the magic, then a version of exactly FormatVersion, then
	// DeserializeFoliagePayload of the rest. Errors: Parse for a missing or wrong magic; UnsupportedVersion for another
	// version (naming it); those of DeserializeFoliagePayload.
	[[nodiscard]] Result<FoliageData> ReadFoliageSource(std::span<const std::byte> source);

	// The complete cooked artifact (CookedHeader + payload, §6.8) of `foliage`, produced by a source of version
	// `importerVersion`. Asserts ValidateFoliageData (through SerializeFoliagePayload).
	[[nodiscard]] Buffer CookFoliage(const FoliageData& foliage, uint32_t importerVersion);

	// The instances of a cooked artifact (both asset managers' loader for AssetType::Foliage, RegisterBuiltinLoaders):
	// ReadCookedArtifact with AssetType::Foliage and FormatVersion, then the payload. Errors: as ReadCookedArtifact and
	// DeserializeFoliagePayload.
	[[nodiscard]] Result<AssetRef<FoliageData>> LoadCookedFoliage(std::span<const std::byte> cooked);

}
