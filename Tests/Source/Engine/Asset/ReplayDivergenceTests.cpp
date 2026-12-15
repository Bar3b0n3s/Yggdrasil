#include "TestsPCH.h"
#include "Engine/Asset/ReplayDivergence.h"

#include "Engine/Core/Hash.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace Engine {

	namespace {

		// A seeded table of `count` entities and the eight world parts, ids and fingerprints drawn by Hash64 from `seed`.
		ReplayDivergenceTable MakeTable(uint64_t seed, size_t count)
		{
			ReplayDivergenceTable table;
			for (size_t part = 0; part < ReplayDivergenceWorldParts.size(); ++part)
				table.WorldParts.push_back(Hash64(seed, 1000 + part));
			for (size_t index = 0; index < count; ++index)
				table.Entities.push_back({ .Entity = UUID(Hash64(seed, index) | 1), .Fingerprint = Hash64(seed, 5000 + index) });
			return table;
		}

		// `table` with the fingerprints of its first `changed` entities changed.
		ReplayDivergenceTable Change(ReplayDivergenceTable table, size_t changed)
		{
			for (size_t index = 0; index < changed; ++index)
				table.Entities[index].Fingerprint = Hash64(table.Entities[index].Fingerprint, 77);
			return table;
		}

		// Of `trials` seeded tables of 24 entities with `changed` of them changed, the ones whose sketch names every changed
		// entity, each Changed, and no other.
		size_t CountCompleteDecodes(size_t changed, size_t trials)
		{
			size_t complete = 0;
			for (size_t trial = 0; trial < trials; ++trial)
			{
				const ReplayDivergenceTable recorded = MakeTable(0x710000 + trial, 24);
				const ReplayDivergenceTable observed = Change(recorded, changed);
				const Result<ReplayDivergenceComparison> comparison = CompareReplayDivergenceSketch(EncodeReplayDivergenceSketch(recorded), observed);
				REQUIRE(comparison.has_value());
				if (!comparison->Complete)
					continue;
				REQUIRE(comparison->Entities.size() == changed);
				for (size_t index = 0; index < changed; ++index)
				{
					CHECK(comparison->Entities[index].Entity == observed.Entities[index].Entity);
					CHECK(comparison->Entities[index].Kind == ReplayDivergenceKind::Changed);
				}
				++complete;
			}
			return complete;
		}

		// The blob of `table` appended to `writer`, which accepts it.
		std::vector<std::byte> AppendTable(ReplayDivergenceDeltaWriter& writer, const ReplayDivergenceTable& table)
		{
			Result<std::vector<std::byte>> blob = writer.Append(table);
			REQUIRE_MESSAGE(blob.has_value(), blob.error().ToString());
			return std::move(*blob);
		}

		std::map<uint64_t, uint64_t> ToMap(const ReplayDivergenceTable& table)
		{
			std::map<uint64_t, uint64_t> entries;
			for (const ReplayDivergenceEntry& entry : table.Entities)
				entries.emplace(entry.Entity.GetValue(), entry.Fingerprint);
			return entries;
		}

	}

	TEST_SUITE("Asset")
	{
		// Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3E: 4 partitions of 12 cells. The decode
		// rates of 20,000 seeded trials each are pinned at their measured values (the lead's simulation of the scheme gave about
		// 99.9 %, 99.4 % and 98.3 % at 4, 8 and 12 changed entities).
		TEST_CASE("ReplayDivergence: a sketch names every entity that differs up to its capacity")
		{
			constexpr size_t Trials = 20000;
			const size_t four = CountCompleteDecodes(4, Trials);
			const size_t eight = CountCompleteDecodes(8, Trials);
			const size_t twelve = CountCompleteDecodes(12, Trials);
			CHECK(four == 19977);
			CHECK(eight == 19880);
			CHECK(twelve == 19684);
			CHECK(eight * 100 >= Trials * 99);
			// One changed entity and an equal table: always named exactly, and nothing for equal tables.
			CHECK(CountCompleteDecodes(1, 200) == 200);
			const ReplayDivergenceTable table = MakeTable(3, 30);
			const Result<ReplayDivergenceComparison> equal = CompareReplayDivergenceSketch(EncodeReplayDivergenceSketch(table), table);
			REQUIRE(equal.has_value());
			CHECK(equal->Complete);
			CHECK(equal->Entities.empty());
			CHECK(equal->WorldParts.empty());
			// An entity only one side holds is Added or Removed; the removed one follows the playback's entities.
			ReplayDivergenceTable played = table;
			const UUID removed = played.Entities[4].Entity;
			played.Entities.erase(played.Entities.begin() + 4);
			played.Entities.push_back({ .Entity = UUID(0x99), .Fingerprint = 5 });
			played.WorldParts[2] ^= 1;
			const Result<ReplayDivergenceComparison> moved = CompareReplayDivergenceSketch(EncodeReplayDivergenceSketch(table), played);
			REQUIRE(moved.has_value());
			CHECK(moved->Complete);
			REQUIRE(moved->Entities.size() == 2);
			CHECK(moved->Entities[0] == ReplayDivergedEntity{ .Entity = UUID(0x99), .Kind = ReplayDivergenceKind::Added });
			CHECK(moved->Entities[1] == ReplayDivergedEntity{ .Entity = removed, .Kind = ReplayDivergenceKind::Removed });
			CHECK(moved->WorldParts == std::vector<size_t>{ 2 });
		}

		TEST_CASE("ReplayDivergence: an overloaded sketch says it names part of the difference and never names a wrong entity")
		{
			size_t named = 0;
			for (uint64_t trial = 0; trial < 300; ++trial)
			{
				CAPTURE(trial);
				const ReplayDivergenceTable recorded = MakeTable(0x720000 + trial, 80);
				const ReplayDivergenceTable observed = Change(recorded, 40);
				const Result<ReplayDivergenceComparison> comparison = CompareReplayDivergenceSketch(EncodeReplayDivergenceSketch(recorded), observed);
				REQUIRE(comparison.has_value());
				CHECK_FALSE(comparison->Complete);
				std::set<uint64_t> changed;
				for (size_t index = 0; index < 40; ++index)
					changed.insert(observed.Entities[index].Entity.GetValue());
				// Each named entity is a changed one; one whose recorded pair stayed in the sketch reads Added, since the sketch
				// cannot tell whether the recording held it.
				for (const ReplayDivergedEntity& entity : comparison->Entities)
				{
					CHECK(changed.contains(entity.Entity.GetValue()));
					CHECK(entity.Kind != ReplayDivergenceKind::Removed);
				}
				named += comparison->Entities.size();
			}
			// The peel still names some of them.
			CHECK(named > 0);
		}

		TEST_CASE("ReplayDivergence: a sketch is 1,217 bytes with eight world parts and the same on every run")
		{
			const ReplayDivergenceTable table = MakeTable(11, 500);
			const std::vector<std::byte> sketch = EncodeReplayDivergenceSketch(table);
			CHECK(sketch.size() == 1217);
			CHECK(GetReplayDivergenceSketchBytes(ReplayDivergenceWorldParts.size()) == 1217);
			CHECK(sketch == EncodeReplayDivergenceSketch(table));
			// The bytes are a function of the table alone: pinned, so a change of the scheme or of a configuration shows.
			CHECK(XXH64(std::span<const std::byte>(sketch)) == 0x7de4f7f20959934bULL);
			CHECK(ValidateReplayDivergenceSketch(sketch));
			// Any other size is refused, and so is a world-part count over 32.
			std::vector<std::byte> shorter = sketch;
			shorter.pop_back();
			CHECK_FALSE(ValidateReplayDivergenceSketch(shorter));
			std::vector<std::byte> overParts = sketch;
			overParts[0] = std::byte{ 33 };
			CHECK_FALSE(ValidateReplayDivergenceSketch(overParts));
			// The text form is canonical base64, read back exactly.
			const std::string text = EncodeReplayDivergenceText(sketch);
			CHECK(text.size() == 1624);
			CHECK(DecodeReplayDivergenceText(text) == std::optional<std::vector<std::byte>>(sketch));
			CHECK_FALSE(DecodeReplayDivergenceText(text.substr(1)).has_value());
			CHECK_FALSE(DecodeReplayDivergenceText("QQ=A").has_value());
			CHECK_FALSE(DecodeReplayDivergenceText("QR==").has_value()); // unused bits set
			CHECK(DecodeReplayDivergenceText("QQ==") == std::optional<std::vector<std::byte>>(std::vector<std::byte>{ std::byte{ 'A' } }));
		}

		TEST_CASE("ReplayDivergence: delta tables rebuild each checkpoint's table exactly; a returning entity keeps its index, a new one appends its id")
		{
			ReplayDivergenceTable first = MakeTable(21, 3); // A, B, C
			ReplayDivergenceTable second = first;
			second.Entities[0].Fingerprint ^= 1; // A changes
			const ReplayDivergenceEntry c = second.Entities[2];
			second.Entities.erase(second.Entities.begin() + 2); // C leaves
			// Two new entities in the table's canonical order: F, then D.
			second.Entities.push_back({ .Entity = UUID(0xF), .Fingerprint = 6 });
			second.Entities.push_back({ .Entity = UUID(0xD), .Fingerprint = 4 });
			ReplayDivergenceTable third = second;
			third.Entities.push_back(c); // C returns, unchanged
			third.WorldParts[0] ^= 2;

			ReplayDivergenceDeltaWriter writer;
			const std::vector<std::byte> blob1 = AppendTable(writer, first);
			const std::vector<std::byte> blob2 = AppendTable(writer, second);
			const std::vector<std::byte> blob3 = AppendTable(writer, third);
			const std::vector<std::byte> blob4 = AppendTable(writer, third);
			constexpr size_t Parts = 1 + 8 * 8;
			// The first table: three new entries, each a gap byte, its id and its fingerprint; no removal.
			CHECK(blob1.size() == Parts + 1 + 3 * (1 + 8 + 8) + 1);
			// A's change (no id), F and D appended with their ids, and C's removal.
			CHECK(blob2.size() == Parts + 1 + (1 + 8) + 2 * (1 + 8 + 8) + 1 + 1);
			// C returns at its own index, without its id.
			CHECK(blob3.size() == Parts + 1 + (1 + 8) + 1);
			// Nothing changed: no entry.
			CHECK(blob4.size() == Parts + 1 + 1);

			ReplayDivergenceDeltaReader reader;
			REQUIRE(reader.Apply(blob1));
			CHECK(ToMap(reader.GetTable()) == ToMap(first));
			REQUIRE(reader.Apply(blob2));
			const ReplayDivergenceTable rebuilt = reader.GetTable();
			CHECK(ToMap(rebuilt) == ToMap(second));
			// In dictionary order: A, B, then F and D as the table listed them.
			REQUIRE(rebuilt.Entities.size() == 4);
			CHECK(rebuilt.Entities[2].Entity == UUID(0xF));
			CHECK(rebuilt.Entities[3].Entity == UUID(0xD));
			REQUIRE(reader.Apply(blob3));
			CHECK(ToMap(reader.GetTable()) == ToMap(third));
			CHECK(reader.GetTable().WorldParts == third.WorldParts);
			CHECK(reader.GetTable().Entities[2].Entity == c.Entity); // its old index
			REQUIRE(reader.Apply(blob4));
			CHECK(ToMap(reader.GetTable()) == ToMap(third));
			// A rebuilt table compares completely, naming every difference.
			ReplayDivergenceTable played = third;
			for (ReplayDivergenceEntry& entry : played.Entities)
				entry.Fingerprint ^= 8;
			const ReplayDivergenceComparison comparison = CompareReplayDivergenceTables(reader.GetTable(), played);
			CHECK(comparison.Complete);
			CHECK(comparison.Entities.size() == played.Entities.size());

			// A blob applied out of order is refused, and leaves the reader as it was.
			ReplayDivergenceDeltaReader fresh;
			CHECK_FALSE(fresh.Apply(blob3));
			REQUIRE(fresh.Apply(blob1));
			CHECK(ToMap(fresh.GetTable()) == ToMap(first));
			// The writer's bytes depend on the tables alone.
			ReplayDivergenceDeltaWriter again;
			CHECK(AppendTable(again, first) == blob1);
			CHECK(AppendTable(again, second) == blob2);
		}

		// The W71.4 review's finding 6: the dictionary never shrinks (every id the chain has seen keeps its entry), so a long
		// exact recording of a game that spawns entities can reach MaxReplayDivergenceDictionaryEntries, which the reader
		// refuses. The writer refuses the table that would pass its cap, unchanged, so no chain is written that the reader
		// refuses (ReplayRecorder then refuses the recording). A cap of 4 stands in for 2^24.
		TEST_CASE("ReplayDivergence: an exact chain's writer refuses a table that would pass its dictionary's cap and is unchanged")
		{
			const ReplayDivergenceTable first = MakeTable(31, 3);
			ReplayDivergenceTable full = first;
			full.Entities.push_back({ .Entity = UUID(0xA1), .Fingerprint = 1 });
			ReplayDivergenceTable over = full;
			over.Entities.push_back({ .Entity = UUID(0xA2), .Fingerprint = 2 });

			ReplayDivergenceDeltaWriter capped(4);
			const std::vector<std::byte> blob1 = AppendTable(capped, first);
			// Two new entities would make five entries: refused, as Validation.
			const Result<std::vector<std::byte>> refused = capped.Append(over);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::Validation);
			// The writer is as it was: it goes on exactly as a writer that never saw the refused table.
			ReplayDivergenceDeltaWriter twin(4);
			REQUIRE(AppendTable(twin, first) == blob1);
			const std::vector<std::byte> blob2 = AppendTable(capped, full);
			CHECK(blob2 == AppendTable(twin, full));
			// A full dictionary still takes its own entities again, changed, removed or returning; a fifth id is refused.
			ReplayDivergenceTable changed = full;
			changed.Entities[0].Fingerprint ^= 1;
			changed.Entities.erase(changed.Entities.begin() + 1);
			const std::vector<std::byte> blob3 = AppendTable(capped, changed);
			const std::vector<std::byte> blob4 = AppendTable(capped, full);
			ReplayDivergenceTable fifth = first;
			fifth.Entities.push_back({ .Entity = UUID(0xA3), .Fingerprint = 3 });
			CHECK_FALSE(capped.Append(fifth).has_value());
			// Every accepted blob reads back as one chain.
			ReplayDivergenceDeltaReader reader;
			for (const std::vector<std::byte>* blob : { &blob1, &blob2, &blob3, &blob4 })
				REQUIRE(reader.Apply(*blob));
			CHECK(ToMap(reader.GetTable()) == ToMap(full));
			// The default cap is the reader's, far above any test's table.
			ReplayDivergenceDeltaWriter unbounded;
			CHECK(unbounded.Append(over).has_value());
		}
	}

}
