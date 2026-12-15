#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// A replay's divergence record (replay format 6; Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision
// 3E; Architecture §6.7): at every state-hash checkpoint and at the final tick, what the recorded session's divergence table
// (PlaySession::ComputeDivergenceTable) was, so a playback whose state hash differs there names the first entity that
// diverged, every differing entity it can and any differing world-level part (ReplayPlayer, decision 3F).
//
// The table: the world parts (ReplayDivergenceWorldParts, each the XXH64 of its block's own bytes), then the (id, entity
// fingerprint) of every entity the scene's canonical serialization writes, in its canonical order, each with Members, every
// component and Body Full (Scene/EntityFingerprint.h).
//
// Two forms, the recording's choice (ReplayDivergenceMode):
//   - Sketch (the default): a partitioned invertible Bloom lookup table of ReplayDivergenceSketchPartitions partitions of
//     ReplayDivergenceSketchPartitionCells cells. Each pair (id, fingerprint), as its 16 little-endian bytes, is added to one
//     cell of each partition p (0 to 3), cell XXH64(pair, seed p + 1) % 12 of it; a cell is {count i32, id XOR u64,
//     fingerprint XOR u64, check XOR u32}, the check the low half of XXH64(pair, seed 5). Blob: u8 world-part count, the parts
//     (u64 each), the 48 cells (24 bytes each, in partition then cell order): 1,217 bytes with eight parts
//     (GetReplayDivergenceSketchBytes). A playback subtracts its own table's sketch and peels the pure cells, which names
//     about a dozen differing entities (CompareReplayDivergenceSketch).
//   - Exact: delta tables against a per-replay entity dictionary rebuilt by reading the blobs in order (the checkpoints', then
//     the final's, skipping null ones). Each blob holds the entities whose fingerprint changed since the previous blob (the
//     first: every entity). Blob: the world parts as above, a varint count of set entries, each a varint index gap (the
//     first the index itself, each later one the index less the previous one less one, so indexes ascend strictly), the u64
//     id when the index is the dictionary's size (a new entity, appended in the table's canonical order; a returning id keeps
//     its index) and the u64 fingerprint; then a varint count of removed entries, each a varint index gap (the same rule).
//     Varints are unsigned LEB128, at most 5 bytes, without a redundant high byte. A rebuilt table names every differing
//     entity (ReplayDivergenceDeltaReader, CompareReplayDivergenceTables).
// Blobs are written in a .replay file as base64 (RFC 4648 with padding; EncodeReplayDivergenceText) and in a cooked replay as
// bytes (ReplayData.h). Every value is little-endian; nothing depends on anything but the tables, so a recording's bytes are
// the same on every run and in every configuration.
//
// Pure functions and value types; thread-safe as values.
namespace Engine {

	// The first replay version with the divergence record (ReplayFormatVersion 6, ReplayData.h).
	inline constexpr uint32_t ReplayDivergenceFormatVersion = 6;
	inline constexpr size_t ReplayDivergenceSketchPartitions = 4;
	inline constexpr size_t ReplayDivergenceSketchPartitionCells = 12;
	inline constexpr size_t ReplayDivergenceSketchCells = ReplayDivergenceSketchPartitions * ReplayDivergenceSketchPartitionCells;
	inline constexpr size_t ReplayDivergenceSketchCellBytes = 24;
	// The most world parts a blob holds (eight in use; a later world-level block appends its part, Architecture §5.1).
	inline constexpr size_t MaxReplayDivergenceWorldParts = 32;
	// The most diverged entities a playback lists (ReplayPlaybackResult::Divergence; its Count names every one).
	inline constexpr size_t MaxReplayDivergedEntities = 64;
	// The most entities an exact chain's dictionary holds: the writer refuses a table past it, and the reader a chain.
	inline constexpr size_t MaxReplayDivergenceDictionaryEntries = size_t{ 1 } << 24;

	// The world parts in table order (PlaySession::ComputeDivergenceTable): Random (the session stream's words), Ids (the id
	// generator's draw count), Structure (the scene header's Name and Seed, then every entity's id in the serializer's order),
	// Native, Ui, SaveData, WorldPause and Locale (their state-hash blocks' bytes).
	inline constexpr std::array<std::string_view, 8> ReplayDivergenceWorldParts = { "Random", "Ids", "Structure", "Native", "Ui", "SaveData", "WorldPause", "Locale" };

	// A sketch blob's size with `worldParts` parts: 1 + 8 x parts + 48 x 24.
	[[nodiscard]] constexpr size_t GetReplayDivergenceSketchBytes(size_t worldParts)
	{
		return 1 + 8 * worldParts + ReplayDivergenceSketchCells * ReplayDivergenceSketchCellBytes;
	}
	static_assert(GetReplayDivergenceSketchBytes(ReplayDivergenceWorldParts.size()) == 1217);

	// The form of a replay's divergence record (the file's "Divergence"; the automation enum ReplayDivergence).
	enum class ReplayDivergenceMode : uint8_t
	{
		Sketch,
		Exact
	};

	[[nodiscard]] std::string_view ReplayDivergenceModeToString(ReplayDivergenceMode mode);
	[[nodiscard]] std::optional<ReplayDivergenceMode> ReplayDivergenceModeFromString(std::string_view text);

	// How a differing entity differs (the automation enum ReplayDivergenceKind): its fingerprint changed, it exists only in the
	// playback, or only in the recording.
	enum class ReplayDivergenceKind : uint8_t
	{
		Changed,
		Added,
		Removed
	};

	[[nodiscard]] std::string_view ReplayDivergenceKindToString(ReplayDivergenceKind kind);

	struct ReplayDivergenceEntry
	{
		UUID Entity{};
		uint64_t Fingerprint = 0;

		[[nodiscard]] bool operator==(const ReplayDivergenceEntry&) const = default;
	};

	// One divergence table: the world parts, then the entities in the playback's or recording's canonical order.
	struct ReplayDivergenceTable
	{
		std::vector<uint64_t> WorldParts{};
		std::vector<ReplayDivergenceEntry> Entities{};
	};

	// A table's sketch blob. The world parts are at most MaxReplayDivergenceWorldParts (asserted).
	[[nodiscard]] std::vector<std::byte> EncodeReplayDivergenceSketch(const ReplayDivergenceTable& table);
	// Validation unless `blob` is a sketch of exactly its size (GetReplayDivergenceSketchBytes of its count, at most 32 parts).
	[[nodiscard]] Status ValidateReplayDivergenceSketch(std::span<const std::byte> blob);

	struct ReplayDivergedEntity
	{
		UUID Entity{};
		ReplayDivergenceKind Kind = ReplayDivergenceKind::Changed;

		[[nodiscard]] bool operator==(const ReplayDivergedEntity&) const = default;
	};

	// What a recorded table and a playback's differ in: every entity named (those of the playback's table in its order, then
	// the removed ones by id), whether that is every differing entity (always for exact tables), and the indexes of the world
	// parts that differ (ReplayDivergenceWorldParts' order; only the parts both tables hold are compared).
	struct ReplayDivergenceComparison
	{
		std::vector<ReplayDivergedEntity> Entities{};
		bool Complete = true;
		std::vector<size_t> WorldParts{};
	};

	// The recorded sketch `recorded` (valid, ValidateReplayDivergenceSketch) against the playback's `observed` table: the
	// observed sketch is subtracted cell by cell and the pure cells (count 1 or -1, a matching check, a pair that maps to the
	// cell) peeled; a recorded-only pair and a played-only pair of one id are Changed, one alone Removed or Added. Complete
	// when the peel empties every cell. A peeled played-only pair missing from `observed`, or a recorded-only one present
	// there, ends the peel as incomplete, so a wrong entity is never named. A recorded-only pair whose id the playback holds
	// is Changed; in an incomplete peel, an entity named by its played-only pair alone reads Added, since the sketch cannot
	// tell whether the recording held it. Errors: Validation for an invalid sketch.
	[[nodiscard]] Result<ReplayDivergenceComparison> CompareReplayDivergenceSketch(std::span<const std::byte> recorded, const ReplayDivergenceTable& observed);
	// Two whole tables (a rebuilt exact chain's and the playback's): always complete.
	[[nodiscard]] ReplayDivergenceComparison CompareReplayDivergenceTables(const ReplayDivergenceTable& recorded, const ReplayDivergenceTable& observed);

	// Writes an exact chain: each Append returns the blob of `table` against the tables appended before. A value type, so a
	// copy continues the chain from the same point (FeatureTestRunner's concatenated recordings).
	class ReplayDivergenceDeltaWriter
	{
	public:
		ReplayDivergenceDeltaWriter() = default;
		// A writer whose dictionary holds at most `maxEntries` entities (at most MaxReplayDivergenceDictionaryEntries,
		// asserted): a test lowers the cap to reach it.
		explicit ReplayDivergenceDeltaWriter(size_t maxEntries);

		// Validation, the writer unchanged, when `table`'s new entities would take the dictionary past its cap (the reader's
		// MaxReplayDivergenceDictionaryEntries by default): the dictionary never shrinks, and the entities a game spawns grow
		// it, so a long recording of a spawning game can reach it (ReplayRecorder then refuses the recording).
		[[nodiscard]] Result<std::vector<std::byte>> Append(const ReplayDivergenceTable& table);
	private:
		std::unordered_map<uint64_t, uint32_t> m_Indexes{};    // id -> dictionary index; looked up, never iterated
		std::vector<std::optional<uint64_t>> m_Fingerprints{}; // by dictionary index: the last table's, nullopt when absent
		size_t m_MaxEntries = MaxReplayDivergenceDictionaryEntries;
	};

	// Reads an exact chain: each Apply checks one blob against the chain read so far and makes its table current. Errors:
	// Validation (unlocated: the caller locates the blob) for a count beyond the bytes left, an index past the dictionary's
	// size, a new id the dictionary holds, a removed index absent from the previous table or set in the same blob, a dictionary
	// over MaxReplayDivergenceDictionaryEntries, more than 32 world parts, a malformed varint or trailing bytes; the reader is
	// then unchanged.
	class ReplayDivergenceDeltaReader
	{
	public:
		[[nodiscard]] Status Apply(std::span<const std::byte> blob);
		// The current table: its world parts, and its entities in dictionary order.
		[[nodiscard]] ReplayDivergenceTable GetTable() const;
	private:
		std::unordered_map<uint64_t, uint32_t> m_Indexes{};
		std::vector<UUID> m_Dictionary{};
		std::vector<std::optional<uint64_t>> m_Fingerprints{};
		std::vector<uint64_t> m_WorldParts{};
	};

	// A blob as a .replay file writes it: base64, RFC 4648, with padding.
	[[nodiscard]] std::string EncodeReplayDivergenceText(std::span<const std::byte> blob);
	// The bytes of canonical base64 text (padding as written by EncodeReplayDivergenceText, no other character, unused bits
	// zero); nullopt otherwise.
	[[nodiscard]] std::optional<std::vector<std::byte>> DecodeReplayDivergenceText(std::string_view text);

}
