#pragma once

#include "Engine/Asset/Asset.h"
#include "Engine/Asset/AssetType.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Heightfields (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decisions 3 and 20): a terrain's height samples as
// an asset (AssetType::Heightfield, format version 2 since M54). Its source file, `<name>.heightfield`, is the 8-byte source
// header ("EHFD" then the uint32 version, little-endian) followed by the payload of that version below; HeightfieldImporter
// (version 1) cooks it into a version 2 payload after its CookedHeader. A heightfield is made by asset.create {type:
// "Heightfield"} (flat), converted from a 16-bit PNG or a RAW heightmap by terrain.importHeightmap (ConvertHeightmap,
// AssetPipeline/Importers/HeightfieldImporter.h), and sculpted and holed by terrain.edit, which rewrites the source
// (EditorCore/Terrain/TerrainEditing.h). Data only:
//   - Resolution x Resolution samples, Resolution in [MinHeightfieldResolution, MaxHeightfieldResolution] (ADR 0028's
//     phase-3 ledger: at most 1025 squared samples); square, because Jolt's height field is (PhysicsShape.h's
//     HeightFieldShapeGeometry).
//   - Sample (x, z) is Heights[x + Resolution * z]: column x along the terrain's local +X, row z along its local +Z, row 0
//     first, as a heightmap image's top row is row 0.
//   - A sample is a uint16 fraction of the terrain's HeightScale: height = sample / 65535 * HeightScale metres above the
//     terrain's origin (TerrainComponent.h), so the format carries no units and an imported 16-bit heightmap keeps its bits.
//   - M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3B): a sample may be a hole (Holes), and every triangle
//     with a hole sample has no surface (Asset/TerrainGeometry.h's hole rule) in the drawing, the physics and the queries.
//     The source keeps version 1 for a heightfield without holes, so every source and its .meta from before M54 stays byte
//     for byte what this build writes; the cooked payload is always version 2, which the caches rebuild once.
//
// Frozen by the M26 contract C26.1; stream T-A implements the payload, the validation and the source reader and writer. M54
// (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3B; ADR 0060's phase-10 ledger, the format versions) adds the
// holes and the payload's version 2, reviewed as a change to a frozen interface.

namespace Engine {

	// ADR 0028's phase-3 ledger: at most 1025 x 1025 samples. At least 3 x 3, the fewest Jolt's height field builds (its
	// sample count rounded up to its block size of 2 must hold two blocks).
	inline constexpr uint32_t MinHeightfieldResolution = 3;
	inline constexpr uint32_t MaxHeightfieldResolution = 1025;
	// The largest sample: a height of exactly HeightScale.
	inline constexpr uint32_t MaxHeightfieldSample = 65535;
	// The source file's magic, its first four bytes.
	inline constexpr std::array<char, 4> HeightfieldSourceMagic = { 'E', 'H', 'F', 'D' };

	// A loaded heightfield (AssetType::Heightfield). Plain data; immutable once loaded.
	struct HeightfieldData : Asset
	{
		static constexpr AssetType StaticType = AssetType::Heightfield;
		// The cooked payload layout below (ADR 0028's phase-3 ledger: a new format at version 1; M54: version 2, the holes), and
		// the newest source file version; a source of a heightfield without holes is written as version 1.
		static constexpr uint16_t FormatVersion = 2;

		HeightfieldData()
			: Asset(StaticType)
		{
		}

		uint32_t Resolution = MinHeightfieldResolution;
		// Resolution^2 samples, row-major from row 0 (see the file comment).
		std::vector<uint16_t> Heights{};
		// M54: empty when no sample is a hole, else Resolution^2 entries in Heights' order, each 1 for a hole and 0 otherwise.
		// Its producers keep it empty once no hole is left (DeserializeHeightfieldPayload, terrain.edit's Fill).
		std::vector<uint8_t> Holes{};
	};

	// M54: whether any sample of `heightfield` is a hole (Holes holds a 1). Pure.
	[[nodiscard]] bool HasHeightfieldHoles(const HeightfieldData& heightfield);

	// M54: whether sample (x, z) is a hole; false without holes. x and z below the resolution, and Holes empty or of
	// Resolution^2 entries (asserted). Pure.
	[[nodiscard]] bool IsHeightfieldHole(const HeightfieldData& heightfield, uint32_t x, uint32_t z);

	// A flat heightfield of `resolution` samples a side, every sample `height` (asset.create's default: 129 and 0). Asserts
	// that the resolution is in range. Pure.
	[[nodiscard]] HeightfieldData MakeFlatHeightfield(uint32_t resolution, uint16_t height = 0);

	// The invariants every producer guarantees and every reader re-checks on untrusted data: Resolution in
	// [MinHeightfieldResolution, MaxHeightfieldResolution], exactly Resolution^2 samples and, M54, Holes empty or exactly
	// Resolution^2 entries, each 0 or 1. Pure. Errors: Validation naming the violation.
	[[nodiscard]] Status ValidateHeightfieldData(const HeightfieldData& heightfield);

	// The payload of `version`, little-endian:
	//   - version 1: uint32 Resolution; Resolution^2 x uint16 Heights (row-major from row 0);
	//   - version 2 (M54, FormatVersion): version 1's, then uint32 HoleCount, the number of hole samples, and, when it is not
	//     0, ceil(Resolution^2 / 8) bytes of hole bits in Heights' order (sample i's bit is bit i % 8 of byte i / 8, least
	//     significant first; the bits past Resolution^2 are 0).
	// Asserts ValidateHeightfieldData, a version of 1 or 2, and no hole for version 1. Pure; equal heightfields give equal
	// bytes in every configuration, which is what makes a stroke through terrain.edit byte-identical to the same stroke made
	// in the editor.
	[[nodiscard]] Buffer SerializeHeightfieldPayload(const HeightfieldData& heightfield, uint16_t version = HeightfieldData::FormatVersion);

	// Reads a payload of `version` written by SerializeHeightfieldPayload, checking Resolution against its limits, the hole
	// count against the samples and the bytes left before anything is allocated, then ValidateHeightfieldData. A version 2
	// payload without holes reads with Holes empty. Never asserts on data (fuzzed: the fuzz target HeightfieldData,
	// "HeightfieldData: 10,000 seeded mutations of a payload and of 16-bit PNG and RAW heightmaps never crash"). Errors:
	// Parse for truncation, a resolution outside its limits, a hole count above the samples or other than the hole bits
	// set, a padding bit set, or trailing bytes; Validation from ValidateHeightfieldData; UnsupportedVersion for a version
	// other than 1 and 2.
	[[nodiscard]] Result<HeightfieldData> DeserializeHeightfieldPayload(std::span<const std::byte> payload,
		uint16_t version = HeightfieldData::FormatVersion);

	// The source file of `heightfield`: the source header (HeightfieldSourceMagic, then the uint32 version) followed by
	// SerializeHeightfieldPayload of that version: 1 without holes (M54: so a heightfield made before holes, or whose holes
	// were all filled, writes the bytes it always did), else 2. What asset.create, terrain.importHeightmap and terrain.edit
	// write. Asserts ValidateHeightfieldData.
	[[nodiscard]] Buffer WriteHeightfieldSource(const HeightfieldData& heightfield);

	// Reads a source file (the importer's input, external input): the magic, then a version of 1 or 2 (M54), then
	// DeserializeHeightfieldPayload of the rest at that version. Errors: Parse for a missing or wrong magic;
	// UnsupportedVersion for another version (naming it); those of DeserializeHeightfieldPayload.
	[[nodiscard]] Result<HeightfieldData> ReadHeightfieldSource(std::span<const std::byte> source);

	// The complete cooked artifact (CookedHeader + payload, §6.8) of `heightfield`, a FormatVersion payload, produced by an
	// importer of version `importerVersion`. Asserts ValidateHeightfieldData (through SerializeHeightfieldPayload).
	[[nodiscard]] Buffer CookHeightfield(const HeightfieldData& heightfield, uint32_t importerVersion);

	// The heightfield of a cooked artifact (both asset managers' loader for AssetType::Heightfield, RegisterBuiltinLoaders):
	// ReadCookedArtifact with AssetType::Heightfield and FormatVersion, then the payload. Errors: as ReadCookedArtifact and
	// DeserializeHeightfieldPayload.
	[[nodiscard]] Result<AssetRef<HeightfieldData>> LoadCookedHeightfield(std::span<const std::byte> cooked);

}
