#include "EnginePCH.h"
#include "Engine/Asset/ReplayDivergence.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/BinaryReader.h"
#include "Engine/Core/BinaryWriter.h"
#include "Engine/Core/Hash.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <unordered_set>

namespace Engine {

	namespace Utils {

		static_assert(std::endian::native == std::endian::little, "the divergence record's pair bytes are little-endian");

		// The seeds of the sketch's four partitions' cell hashes, and of the check.
		inline constexpr uint64_t SketchCheckSeed = 5;
		// The most peels a comparison makes: more than any consistent difference of two tables can need (each peel removes one
		// element), so a corrupt sketch cannot loop.
		inline constexpr size_t MaxSketchPeels = 4096;
		// The longest varint the chain writes: a count or gap below 2^32.
		inline constexpr size_t MaxVarintBytes = 5;

		static Error MakeDivergenceError(std::string message)
		{
			return Error(ErrorCode::Validation, std::move(message));
		}

		static std::array<std::byte, 16> GetPairBytes(uint64_t id, uint64_t fingerprint)
		{
			std::array<std::byte, 16> bytes{};
			std::memcpy(bytes.data(), &id, sizeof(id));
			std::memcpy(bytes.data() + sizeof(id), &fingerprint, sizeof(fingerprint));
			return bytes;
		}

		static size_t GetSketchCell(std::span<const std::byte> pair, size_t partition)
		{
			const uint64_t hash = XXH64(pair, partition + 1);
			return partition * ReplayDivergenceSketchPartitionCells + static_cast<size_t>(hash % ReplayDivergenceSketchPartitionCells);
		}

		static uint32_t GetSketchCheck(std::span<const std::byte> pair)
		{
			return static_cast<uint32_t>(XXH64(pair, SketchCheckSeed));
		}

		struct SketchCell
		{
			int64_t Count = 0; // i32 in the blob; the subtraction of two blobs' counts stays exact here
			uint64_t Id = 0;
			uint64_t Fingerprint = 0;
			uint32_t Check = 0;

			[[nodiscard]] bool IsEmpty() const { return Count == 0 && Id == 0 && Fingerprint == 0 && Check == 0; }
		};

		struct Sketch
		{
			std::vector<uint64_t> WorldParts{};
			std::array<SketchCell, ReplayDivergenceSketchCells> Cells{};

			void Toggle(uint64_t id, uint64_t fingerprint, int64_t sign)
			{
				const std::array<std::byte, 16> pair = GetPairBytes(id, fingerprint);
				const uint32_t check = GetSketchCheck(pair);
				for (size_t partition = 0; partition < ReplayDivergenceSketchPartitions; ++partition)
				{
					SketchCell& cell = Cells[GetSketchCell(pair, partition)];
					cell.Count += sign;
					cell.Id ^= id;
					cell.Fingerprint ^= fingerprint;
					cell.Check ^= check;
				}
			}
		};

		static Sketch BuildSketch(const ReplayDivergenceTable& table)
		{
			Sketch sketch;
			sketch.WorldParts = table.WorldParts;
			for (const ReplayDivergenceEntry& entry : table.Entities)
				sketch.Toggle(entry.Entity.GetValue(), entry.Fingerprint, 1);
			return sketch;
		}

		static Result<Sketch> ReadSketch(std::span<const std::byte> blob)
		{
			ENGINE_TRY(ValidateReplayDivergenceSketch(blob));
			BinaryReader reader(blob);
			Sketch sketch;
			ENGINE_TRY_ASSIGN(const uint8_t parts, reader.ReadU8());
			for (uint8_t i = 0; i < parts; ++i)
			{
				ENGINE_TRY_ASSIGN(const uint64_t part, reader.ReadU64());
				sketch.WorldParts.push_back(part);
			}
			for (SketchCell& cell : sketch.Cells)
			{
				ENGINE_TRY_ASSIGN(const int32_t count, reader.ReadI32());
				cell.Count = count;
				ENGINE_TRY_ASSIGN(cell.Id, reader.ReadU64());
				ENGINE_TRY_ASSIGN(cell.Fingerprint, reader.ReadU64());
				ENGINE_TRY_ASSIGN(cell.Check, reader.ReadU32());
			}
			return sketch;
		}

		static std::vector<size_t> CompareWorldParts(std::span<const uint64_t> recorded, std::span<const uint64_t> observed)
		{
			std::vector<size_t> differing;
			for (size_t index = 0; index < std::min(recorded.size(), observed.size()); ++index)
			{
				if (recorded[index] != observed[index])
					differing.push_back(index);
			}
			return differing;
		}

		// The named ids in report order: the observed table's entities in its order, then the removed ones by id.
		static std::vector<ReplayDivergedEntity> OrderDiverged(const ReplayDivergenceTable& observed, const std::map<uint64_t, ReplayDivergenceKind>& named)
		{
			std::vector<ReplayDivergedEntity> ordered;
			ordered.reserve(named.size());
			for (const ReplayDivergenceEntry& entry : observed.Entities)
			{
				if (const auto found = named.find(entry.Entity.GetValue()); found != named.end() && found->second != ReplayDivergenceKind::Removed)
					ordered.push_back({ .Entity = entry.Entity, .Kind = found->second });
			}
			for (const auto& [id, kind] : named)
			{
				if (kind == ReplayDivergenceKind::Removed)
					ordered.push_back({ .Entity = UUID(id), .Kind = kind });
			}
			return ordered;
		}

		static void WriteVarint(BinaryWriter& writer, uint64_t value)
		{
			while (value >= 0x80)
			{
				writer.WriteU8(static_cast<uint8_t>((value & 0x7F) | 0x80));
				value >>= 7;
			}
			writer.WriteU8(static_cast<uint8_t>(value));
		}

		static Result<uint64_t> ReadVarint(BinaryReader& reader)
		{
			uint64_t value = 0;
			for (size_t index = 0; index < MaxVarintBytes; ++index)
			{
				ENGINE_TRY_ASSIGN(const uint8_t byte, reader.ReadU8());
				value |= static_cast<uint64_t>(byte & 0x7F) << (7 * index);
				if ((byte & 0x80) == 0)
				{
					if (byte == 0 && index > 0)
						return std::unexpected(MakeDivergenceError("a varint has a redundant high byte"));
					return value;
				}
			}
			return std::unexpected(MakeDivergenceError(std::format("a varint is longer than {} bytes", MaxVarintBytes)));
		}

		static void WriteWorldParts(BinaryWriter& writer, std::span<const uint64_t> parts)
		{
			ENGINE_CORE_ASSERT(parts.size() <= MaxReplayDivergenceWorldParts, "A divergence table holds more than 32 world parts");
			writer.WriteU8(static_cast<uint8_t>(parts.size()));
			for (const uint64_t part : parts)
				writer.WriteU64(part);
		}

		static Result<std::vector<uint64_t>> ReadWorldParts(BinaryReader& reader)
		{
			ENGINE_TRY_ASSIGN(const uint8_t count, reader.ReadU8());
			if (count > MaxReplayDivergenceWorldParts)
				return std::unexpected(MakeDivergenceError(std::format("{} world parts; at most {}", count, MaxReplayDivergenceWorldParts)));
			std::vector<uint64_t> parts;
			parts.reserve(count);
			for (uint8_t i = 0; i < count; ++i)
			{
				ENGINE_TRY_ASSIGN(const uint64_t part, reader.ReadU64());
				parts.push_back(part);
			}
			return parts;
		}

		constexpr std::string_view Base64Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

		static int DecodeBase64Character(char character)
		{
			const size_t found = Base64Alphabet.find(character);
			return found == std::string_view::npos ? -1 : static_cast<int>(found);
		}

	}

	std::string_view ReplayDivergenceModeToString(ReplayDivergenceMode mode)
	{
		return mode == ReplayDivergenceMode::Exact ? "Exact" : "Sketch";
	}

	std::optional<ReplayDivergenceMode> ReplayDivergenceModeFromString(std::string_view text)
	{
		if (text == "Sketch")
			return ReplayDivergenceMode::Sketch;
		if (text == "Exact")
			return ReplayDivergenceMode::Exact;
		return std::nullopt;
	}

	std::string_view ReplayDivergenceKindToString(ReplayDivergenceKind kind)
	{
		switch (kind)
		{
			case ReplayDivergenceKind::Added:   return "Added";
			case ReplayDivergenceKind::Removed: return "Removed";
			case ReplayDivergenceKind::Changed: break;
		}
		return "Changed";
	}

	std::vector<std::byte> EncodeReplayDivergenceSketch(const ReplayDivergenceTable& table)
	{
		const Utils::Sketch sketch = Utils::BuildSketch(table);
		BinaryWriter writer;
		Utils::WriteWorldParts(writer, sketch.WorldParts);
		for (const Utils::SketchCell& cell : sketch.Cells)
		{
			writer.WriteI32(static_cast<int32_t>(cell.Count));
			writer.WriteU64(cell.Id);
			writer.WriteU64(cell.Fingerprint);
			writer.WriteU32(cell.Check);
		}
		const std::span<const std::byte> data = writer.GetData();
		return { data.begin(), data.end() };
	}

	Status ValidateReplayDivergenceSketch(std::span<const std::byte> blob)
	{
		if (blob.empty())
			return std::unexpected(Utils::MakeDivergenceError("a sketch needs its world-part count"));
		const size_t parts = std::to_integer<size_t>(blob[0]);
		if (parts > MaxReplayDivergenceWorldParts)
			return std::unexpected(Utils::MakeDivergenceError(std::format("{} world parts; at most {}", parts, MaxReplayDivergenceWorldParts)));
		if (blob.size() != GetReplayDivergenceSketchBytes(parts))
		{
			return std::unexpected(Utils::MakeDivergenceError(
				std::format("a sketch of {} world parts holds exactly {} bytes (got {})", parts, GetReplayDivergenceSketchBytes(parts), blob.size())));
		}
		return {};
	}

	Result<ReplayDivergenceComparison> CompareReplayDivergenceSketch(std::span<const std::byte> recorded, const ReplayDivergenceTable& observed)
	{
		ENGINE_TRY_ASSIGN(Utils::Sketch difference, Utils::ReadSketch(recorded));
		ReplayDivergenceComparison comparison;
		comparison.WorldParts = Utils::CompareWorldParts(difference.WorldParts, observed.WorldParts);
		std::unordered_map<uint64_t, uint64_t> observedFingerprints;
		observedFingerprints.reserve(observed.Entities.size());
		for (const ReplayDivergenceEntry& entry : observed.Entities)
		{
			observedFingerprints.emplace(entry.Entity.GetValue(), entry.Fingerprint);
			difference.Toggle(entry.Entity.GetValue(), entry.Fingerprint, -1);
		}

		// The peel: +1 a pair only the recording holds, -1 one only the playback holds.
		std::map<uint64_t, std::pair<bool, bool>> sides; // id -> (recorded-only seen, played-only seen)
		bool consistent = true;
		for (size_t peels = 0; consistent && peels < Utils::MaxSketchPeels; ++peels)
		{
			bool peeled = false;
			for (size_t index = 0; index < difference.Cells.size(); ++index)
			{
				const Utils::SketchCell& cell = difference.Cells[index];
				if (cell.Count != 1 && cell.Count != -1)
					continue;
				const std::array<std::byte, 16> pair = Utils::GetPairBytes(cell.Id, cell.Fingerprint);
				if (Utils::GetSketchCheck(pair) != cell.Check || Utils::GetSketchCell(pair, index / ReplayDivergenceSketchPartitionCells) != index)
					continue;
				const uint64_t id = cell.Id;
				const uint64_t fingerprint = cell.Fingerprint;
				const int64_t sign = cell.Count;
				const auto found = observedFingerprints.find(id);
				const bool inObserved = found != observedFingerprints.end() && found->second == fingerprint;
				// A played-only pair must be the playback's, and a recorded-only one cannot be: otherwise the cell only looked pure.
				if ((sign < 0) != inObserved)
				{
					consistent = false;
					break;
				}
				std::pair<bool, bool>& side = sides[id];
				(sign > 0 ? side.first : side.second) = true;
				difference.Toggle(id, fingerprint, -sign);
				peeled = true;
				break;
			}
			if (!peeled)
				break;
		}
		comparison.Complete = consistent && std::ranges::all_of(difference.Cells, [](const Utils::SketchCell& cell)
		{
			return cell.IsEmpty();
		});
		std::map<uint64_t, ReplayDivergenceKind> named;
		for (const auto& [id, side] : sides)
		{
			const auto [recordedOnly, playedOnly] = side;
			named.emplace(id, recordedOnly && playedOnly ? ReplayDivergenceKind::Changed : recordedOnly ? ReplayDivergenceKind::Removed
																										: ReplayDivergenceKind::Added);
		}
		// An id whose recorded pair was peeled but whose played pair was not is Changed when the playback holds it.
		for (auto& [id, kind] : named)
		{
			if (kind == ReplayDivergenceKind::Removed && observedFingerprints.contains(id))
				kind = ReplayDivergenceKind::Changed;
		}
		comparison.Entities = Utils::OrderDiverged(observed, named);
		return comparison;
	}

	ReplayDivergenceComparison CompareReplayDivergenceTables(const ReplayDivergenceTable& recorded, const ReplayDivergenceTable& observed)
	{
		ReplayDivergenceComparison comparison;
		comparison.WorldParts = Utils::CompareWorldParts(recorded.WorldParts, observed.WorldParts);
		std::unordered_map<uint64_t, uint64_t> recordedFingerprints;
		recordedFingerprints.reserve(recorded.Entities.size());
		for (const ReplayDivergenceEntry& entry : recorded.Entities)
			recordedFingerprints.emplace(entry.Entity.GetValue(), entry.Fingerprint);
		std::map<uint64_t, ReplayDivergenceKind> named;
		std::unordered_set<uint64_t> seen;
		seen.reserve(observed.Entities.size());
		for (const ReplayDivergenceEntry& entry : observed.Entities)
		{
			seen.insert(entry.Entity.GetValue());
			const auto found = recordedFingerprints.find(entry.Entity.GetValue());
			if (found == recordedFingerprints.end())
				named.emplace(entry.Entity.GetValue(), ReplayDivergenceKind::Added);
			else if (found->second != entry.Fingerprint)
				named.emplace(entry.Entity.GetValue(), ReplayDivergenceKind::Changed);
		}
		for (const ReplayDivergenceEntry& entry : recorded.Entities)
		{
			if (!seen.contains(entry.Entity.GetValue()))
				named.emplace(entry.Entity.GetValue(), ReplayDivergenceKind::Removed);
		}
		comparison.Entities = Utils::OrderDiverged(observed, named);
		return comparison;
	}

	ReplayDivergenceDeltaWriter::ReplayDivergenceDeltaWriter(size_t maxEntries)
		: m_MaxEntries(maxEntries)
	{
		ENGINE_CORE_ASSERT(maxEntries <= MaxReplayDivergenceDictionaryEntries, "A divergence chain's cap is at most the reader's");
	}

	Result<std::vector<std::byte>> ReplayDivergenceDeltaWriter::Append(const ReplayDivergenceTable& table)
	{
		const size_t previousSize = m_Fingerprints.size();
		// The new entities' indexes follow the dictionary in the table's order (`added`, its ids in `addedIds`); nothing is kept
		// until the table is accepted, so a refused one leaves the writer as it was.
		std::unordered_map<uint64_t, uint32_t> added;
		std::vector<uint64_t> addedIds;
		std::vector<uint32_t> indexes;
		indexes.reserve(table.Entities.size());
		for (const ReplayDivergenceEntry& entry : table.Entities)
		{
			const uint64_t id = entry.Entity.GetValue();
			if (const auto known = m_Indexes.find(id); known != m_Indexes.end())
			{
				indexes.push_back(known->second);
				continue;
			}
			const auto [found, inserted] = added.try_emplace(id, static_cast<uint32_t>(previousSize + addedIds.size()));
			if (inserted)
			{
				if (previousSize + addedIds.size() >= m_MaxEntries)
				{
					return std::unexpected(Utils::MakeDivergenceError(
						std::format("the exact divergence record's dictionary would hold more than {} entities (every entity a recording has seen keeps its entry)", m_MaxEntries)));
				}
				addedIds.push_back(id);
			}
			indexes.push_back(found->second);
		}
		std::vector<std::optional<uint64_t>> next(previousSize + addedIds.size());
		for (size_t entry = 0; entry < table.Entities.size(); ++entry)
			next[indexes[entry]] = table.Entities[entry].Fingerprint;

		BinaryWriter writer;
		Utils::WriteWorldParts(writer, table.WorldParts);
		std::vector<uint32_t> set;
		std::vector<uint32_t> removed;
		for (size_t index = 0; index < next.size(); ++index)
		{
			const std::optional<uint64_t> before = index < previousSize ? m_Fingerprints[index] : std::nullopt;
			if (next[index].has_value() && next[index] != before)
				set.push_back(static_cast<uint32_t>(index));
			else if (!next[index].has_value() && before.has_value())
				removed.push_back(static_cast<uint32_t>(index));
		}
		Utils::WriteVarint(writer, set.size());
		int64_t previous = -1;
		for (const uint32_t index : set)
		{
			Utils::WriteVarint(writer, static_cast<uint64_t>(index - previous - 1));
			previous = index;
			if (index >= previousSize)
				writer.WriteU64(addedIds[index - previousSize]);
			writer.WriteU64(*next[index]);
		}
		Utils::WriteVarint(writer, removed.size());
		previous = -1;
		for (const uint32_t index : removed)
		{
			Utils::WriteVarint(writer, static_cast<uint64_t>(index - previous - 1));
			previous = index;
		}
		for (size_t index = 0; index < addedIds.size(); ++index)
			m_Indexes.emplace(addedIds[index], static_cast<uint32_t>(previousSize + index));
		m_Fingerprints = std::move(next);
		const std::span<const std::byte> data = writer.GetData();
		return std::vector<std::byte>(data.begin(), data.end());
	}

	Status ReplayDivergenceDeltaReader::Apply(std::span<const std::byte> blob)
	{
		BinaryReader reader(blob);
		ENGINE_TRY_ASSIGN(std::vector<uint64_t> parts, Utils::ReadWorldParts(reader));
		std::unordered_map<uint64_t, uint32_t> addedIndexes;
		std::vector<UUID> added;
		std::vector<std::pair<uint32_t, uint64_t>> set;
		ENGINE_TRY_ASSIGN(const uint64_t setCount, Utils::ReadVarint(reader));
		// A set entry is at least a gap byte and a fingerprint.
		if (setCount > reader.GetRemaining() / 9)
			return std::unexpected(Utils::MakeDivergenceError("the set entries' count exceeds the bytes left"));
		int64_t previous = -1;
		for (uint64_t entry = 0; entry < setCount; ++entry)
		{
			ENGINE_TRY_ASSIGN(const uint64_t gap, Utils::ReadVarint(reader));
			const uint64_t index = static_cast<uint64_t>(previous + 1) + gap;
			const size_t size = m_Dictionary.size() + added.size();
			if (index > size)
				return std::unexpected(Utils::MakeDivergenceError(std::format("set index {} is past the dictionary's {} entries", index, size)));
			if (index == size)
			{
				if (size >= MaxReplayDivergenceDictionaryEntries)
					return std::unexpected(Utils::MakeDivergenceError(std::format("the dictionary would hold more than {} entities", MaxReplayDivergenceDictionaryEntries)));
				ENGINE_TRY_ASSIGN(const uint64_t id, reader.ReadU64());
				if (m_Indexes.contains(id) || !addedIndexes.try_emplace(id, static_cast<uint32_t>(index)).second)
					return std::unexpected(Utils::MakeDivergenceError(std::format("new entity {} is in the dictionary already", UUID(id).ToString())));
				added.emplace_back(id);
			}
			ENGINE_TRY_ASSIGN(const uint64_t fingerprint, reader.ReadU64());
			set.emplace_back(static_cast<uint32_t>(index), fingerprint);
			previous = static_cast<int64_t>(index);
		}
		std::vector<uint32_t> removed;
		ENGINE_TRY_ASSIGN(const uint64_t removedCount, Utils::ReadVarint(reader));
		if (removedCount > reader.GetRemaining())
			return std::unexpected(Utils::MakeDivergenceError("the removed entries' count exceeds the bytes left"));
		previous = -1;
		size_t nextSet = 0;
		for (uint64_t entry = 0; entry < removedCount; ++entry)
		{
			ENGINE_TRY_ASSIGN(const uint64_t gap, Utils::ReadVarint(reader));
			const uint64_t index = static_cast<uint64_t>(previous + 1) + gap;
			if (index >= m_Fingerprints.size() || !m_Fingerprints[index].has_value())
				return std::unexpected(Utils::MakeDivergenceError(std::format("removed index {} is not in the previous table", index)));
			while (nextSet < set.size() && set[nextSet].first < index)
				++nextSet;
			if (nextSet < set.size() && set[nextSet].first == index)
				return std::unexpected(Utils::MakeDivergenceError(std::format("index {} is both set and removed", index)));
			removed.push_back(static_cast<uint32_t>(index));
			previous = static_cast<int64_t>(index);
		}
		if (!reader.IsAtEnd())
			return std::unexpected(Utils::MakeDivergenceError("trailing bytes after the removed entries"));

		for (const UUID id : added)
		{
			m_Indexes.emplace(id.GetValue(), static_cast<uint32_t>(m_Dictionary.size()));
			m_Dictionary.push_back(id);
		}
		m_Fingerprints.resize(m_Dictionary.size());
		for (const auto& [index, fingerprint] : set)
			m_Fingerprints[index] = fingerprint;
		for (const uint32_t index : removed)
			m_Fingerprints[index].reset();
		m_WorldParts = std::move(parts);
		return {};
	}

	ReplayDivergenceTable ReplayDivergenceDeltaReader::GetTable() const
	{
		ReplayDivergenceTable table;
		table.WorldParts = m_WorldParts;
		for (size_t index = 0; index < m_Dictionary.size(); ++index)
		{
			if (m_Fingerprints[index].has_value())
				table.Entities.push_back({ .Entity = m_Dictionary[index], .Fingerprint = *m_Fingerprints[index] });
		}
		return table;
	}

	std::string EncodeReplayDivergenceText(std::span<const std::byte> blob)
	{
		std::string text;
		text.reserve((blob.size() + 2) / 3 * 4);
		for (size_t index = 0; index < blob.size(); index += 3)
		{
			const size_t count = std::min<size_t>(3, blob.size() - index);
			uint32_t group = 0;
			for (size_t byte = 0; byte < 3; ++byte)
				group = (group << 8) | (byte < count ? std::to_integer<uint32_t>(blob[index + byte]) : 0U);
			for (size_t character = 0; character < 4; ++character)
				text.push_back(character <= count ? Utils::Base64Alphabet[(group >> (18 - 6 * character)) & 0x3F] : '=');
		}
		return text;
	}

	std::optional<std::vector<std::byte>> DecodeReplayDivergenceText(std::string_view text)
	{
		if (text.size() % 4 != 0)
			return std::nullopt;
		std::vector<std::byte> bytes;
		bytes.reserve(text.size() / 4 * 3);
		for (size_t index = 0; index < text.size(); index += 4)
		{
			const bool last = index + 4 == text.size();
			const size_t padding = last ? (text[index + 3] == '=' ? (text[index + 2] == '=' ? 2 : 1) : 0) : 0;
			uint32_t group = 0;
			for (size_t character = 0; character < 4; ++character)
			{
				const int value = character < 4 - padding ? Utils::DecodeBase64Character(text[index + character]) : 0;
				if (value < 0)
					return std::nullopt;
				group = (group << 6) | static_cast<uint32_t>(value);
			}
			// Canonical: the bits a padded group leaves unused are zero.
			if ((padding == 1 && (group & 0xFF) != 0) || (padding == 2 && (group & 0xFFFF) != 0))
				return std::nullopt;
			for (size_t byte = 0; byte < 3 - padding; ++byte)
				bytes.push_back(static_cast<std::byte>((group >> (16 - 8 * byte)) & 0xFF));
		}
		return bytes;
	}

}
