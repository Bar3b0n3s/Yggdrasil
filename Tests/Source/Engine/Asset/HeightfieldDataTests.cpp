#include "TestsPCH.h"

#include "Engine/Asset/HeightfieldData.h"

#include "Engine/Asset/AssetLoaderRegistry.h"
#include "Engine/Asset/CookedFormat.h"
#include "Engine/AssetPipeline/Importers/HeightfieldImporter.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Random.h"
#include "Support/Fuzz.h"
#include "Support/TestData.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// Heightfields (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decisions 20 and 21, stream T-A): the format version
// 1, its source file and the fuzz target, which also mutates the heightmaps the importer converts (decision 24). M54
// (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3B): version 2's holes.

namespace Engine {

	namespace {

		// A 5 x 5 ramp rising along +X: sample (x, z) = x * 16384 (the last column 65535).
		HeightfieldData MakeRamp()
		{
			HeightfieldData heightfield = MakeFlatHeightfield(5);
			for (uint32_t z = 0; z < 5; ++z)
			{
				for (uint32_t x = 0; x < 5; ++x)
					heightfield.Heights[x + 5 * z] = static_cast<uint16_t>(x == 4 ? MaxHeightfieldSample : x * 16384);
			}
			return heightfield;
		}

		// M54: the ramp with samples (1, 1), (3, 2) and (4, 4) holes.
		HeightfieldData MakeHoledRamp()
		{
			HeightfieldData heightfield = MakeRamp();
			heightfield.Holes.assign(25, 0);
			heightfield.Holes[1 + 5 * 1] = 1;
			heightfield.Holes[3 + 5 * 2] = 1;
			heightfield.Holes[4 + 5 * 4] = 1;
			return heightfield;
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("HeightfieldData: the artifact names its type and format version, its loader is registered and a flat one is level")
		{
			CHECK(HeightfieldData::StaticType == AssetType::Heightfield);
			CHECK(HeightfieldData::FormatVersion == 2);
			CHECK(GetCookedFormatVersion(AssetType::Heightfield) == HeightfieldData::FormatVersion);
			AssetLoaderRegistry loaders;
			RegisterBuiltinLoaders(loaders);
			REQUIRE(loaders.Find(AssetType::Heightfield) != nullptr);
			const std::byte payload[1] = {};
			const Result<AssetRef<HeightfieldData>> newer =
				LoadCookedHeightfield(WriteCookedArtifact(AssetType::Heightfield, HeightfieldData::FormatVersion + 1, 1, payload));
			REQUIRE_FALSE(newer.has_value());
			CHECK(newer.error().GetCode() == ErrorCode::UnsupportedVersion);
			// ADR 0028's phase-3 ledger: at most 1025 x 1025 samples.
			CHECK(MaxHeightfieldResolution == 1025);
			const HeightfieldData flat = MakeFlatHeightfield(129, 300);
			CHECK(flat.Resolution == 129);
			REQUIRE(flat.Heights.size() == 129u * 129u);
			CHECK(flat.Heights.front() == 300);
			CHECK(flat.Heights.back() == 300);
		}

		TEST_CASE("HeightfieldData: a payload and a source file round-trip the samples byte for byte")
		{
			const HeightfieldData ramp = MakeRamp();
			REQUIRE(ValidateHeightfieldData(ramp).has_value());
			const Buffer payload = SerializeHeightfieldPayload(ramp, 1);
			REQUIRE(payload.size() == 4 + 25 * 2);
			// Little-endian: sample (1, 0) = 16384 = 0x4000 at bytes 6 and 7.
			CHECK(payload[6] == std::byte{ 0x00 });
			CHECK(payload[7] == std::byte{ 0x40 });
			const Result<HeightfieldData> read = DeserializeHeightfieldPayload(payload, 1);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			CHECK(read->Heights == ramp.Heights);
			const Buffer source = WriteHeightfieldSource(ramp);
			REQUIRE(source.size() == 8 + payload.size());
			const Result<HeightfieldData> fromSource = ReadHeightfieldSource(source);
			REQUIRE_MESSAGE(fromSource.has_value(), fromSource.error().ToString());
			CHECK(fromSource->Heights == ramp.Heights);
			HeightfieldData tooLarge;
			tooLarge.Resolution = MaxHeightfieldResolution + 1;
			tooLarge.Heights.assign(static_cast<size_t>(tooLarge.Resolution) * tooLarge.Resolution, 0);
			CHECK(ValidateHeightfieldData(tooLarge).error().GetCode() == ErrorCode::Validation);
		}

		// The milestone review: the target also mutates the heightmap sources terrain.importHeightmap converts from any file
		// (AssetPipeline/Importers/HeightfieldImporter.h's ConvertHeightmap): the 16-bit grey PNG fixture, whose stored deflate
		// blocks let a mutation reach stb_image's 16-bit unfiltering and ConvertPng16's checks and copy, and the ramp's samples
		// as a RAW, in turn with the payload, as LutData's target alternates its .cube text and its payload.
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3B): the payload seed is a version 2 payload with holes,
		// and a fourth seed a version 2 source with holes, mutated through ReadHeightfieldSource (both versions' readers).
		TEST_CASE("HeightfieldData: 10,000 seeded mutations of a payload and of 16-bit PNG and RAW heightmaps never crash" * doctest::test_suite(Test::FuzzSuite))
		{
			const HeightfieldData ramp = MakeRamp();
			const Buffer payload = SerializeHeightfieldPayload(MakeHoledRamp());
			REQUIRE(DeserializeHeightfieldPayload(payload).has_value());
			const Buffer holedSource = WriteHeightfieldSource(MakeHoledRamp());
			REQUIRE(ReadHeightfieldSource(holedSource).has_value());
			const Result<Buffer> png = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Heightmaps/Ramp16.png"));
			REQUIRE_MESSAGE(png.has_value(), png.error().ToString());
			REQUIRE(ConvertHeightmap(*png, HeightmapSourceKind::Png16).has_value());
			Buffer raw;
			for (const uint16_t sample : ramp.Heights)
			{
				raw.push_back(static_cast<std::byte>(sample & 0xFFU));
				raw.push_back(static_cast<std::byte>(sample >> 8U));
			}
			REQUIRE(ConvertHeightmap(raw, HeightmapSourceKind::Raw16).has_value());
			const std::array<const Buffer*, 4> seeds = { &payload, &*png, &raw, &holedSource };
			const Test::FuzzRun run = Test::RunFuzzCase(0x4EF1, 10000, [&seeds](Random& random, uint64_t index)
			{
				// Iteration i mutates the payload, the PNG, the RAW or the holed source as i mod 4 is 0, 1, 2 or 3; whatever a
				// reader accepts is a valid heightfield.
				const uint64_t kind = index % seeds.size();
				Buffer mutated = *seeds[kind];
				Test::MutateBytes(mutated, random);
				const HeightmapSourceKind source = kind == 1 ? HeightmapSourceKind::Png16 : HeightmapSourceKind::Raw16;
				Result<HeightfieldData> read = MakeError(ErrorCode::Parse, "unread");
				if (kind == 0)
					read = DeserializeHeightfieldPayload(mutated);
				else if (kind == 3)
					read = ReadHeightfieldSource(mutated);
				else
					read = ConvertHeightmap(mutated, source);
				if (!read.has_value())
					return false;
				CHECK(ValidateHeightfieldData(*read).has_value());
				return true;
			});
			if (Test::IsFuzzSample(run.Range))
				CHECK(run.Counts.Rejected > 0);
		}

		// The readers never trust what they read: a source names its format and version first, and a payload holds exactly its
		// resolution's samples (decision 20).
		TEST_CASE("HeightfieldData: another magic or version, a resolution out of range, a truncated payload and trailing bytes are refused")
		{
			const Buffer payload = SerializeHeightfieldPayload(MakeRamp(), 1);
			const Buffer source = WriteHeightfieldSource(MakeRamp());
			REQUIRE(source.size() == 8 + payload.size());
			CHECK(source[0] == std::byte{ 'E' });
			CHECK(source[3] == std::byte{ 'D' });
			CHECK(source[4] == std::byte{ 1 });

			Buffer magic = source;
			magic[0] = std::byte{ 'X' };
			CHECK(ReadHeightfieldSource(magic).error().GetCode() == ErrorCode::Parse);
			CHECK(ReadHeightfieldSource(std::span(source).first(3)).error().GetCode() == ErrorCode::Parse);
			// M54: versions 1 and 2 are read; 3 is newer.
			Buffer newer = source;
			newer[4] = std::byte{ 3 };
			CHECK(ReadHeightfieldSource(newer).error().GetCode() == ErrorCode::UnsupportedVersion);
			CHECK(ReadHeightfieldSource(std::span(source).first(6)).error().GetCode() == ErrorCode::Parse);

			Buffer truncated = payload;
			truncated.pop_back();
			CHECK(DeserializeHeightfieldPayload(truncated, 1).error().GetCode() == ErrorCode::Parse);
			Buffer trailing = payload;
			trailing.push_back(std::byte{ 0 });
			CHECK(DeserializeHeightfieldPayload(trailing, 1).error().GetCode() == ErrorCode::Parse);
			for (const uint32_t resolution : { 0u, 2u, MaxHeightfieldResolution + 1, 0xFFFFFFFFu })
			{
				CAPTURE(resolution);
				Buffer sized = payload;
				for (size_t index = 0; index < 4; ++index)
					sized[index] = static_cast<std::byte>((resolution >> (8 * index)) & 0xFFU);
				CHECK(DeserializeHeightfieldPayload(sized, 1).error().GetCode() == ErrorCode::Parse);
			}

			HeightfieldData short3 = MakeFlatHeightfield(3);
			short3.Heights.pop_back();
			CHECK(ValidateHeightfieldData(short3).error().GetCode() == ErrorCode::Validation);
			HeightfieldData small;
			small.Resolution = MinHeightfieldResolution - 1;
			small.Heights.assign(4, 0);
			CHECK(ValidateHeightfieldData(small).error().GetCode() == ErrorCode::Validation);
			CHECK(ValidateHeightfieldData(MakeFlatHeightfield(MaxHeightfieldResolution)).has_value());

			// A cooked artifact reads back to the same samples.
			const Result<AssetRef<HeightfieldData>> cooked = LoadCookedHeightfield(CookHeightfield(MakeRamp(), 1));
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			CHECK((*cooked)->Heights == MakeRamp().Heights);
			CHECK((*cooked)->Holes.empty());
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3B): a version 2 payload carries the hole count and the
		// hole bits after the samples; a heightfield without holes writes the version 1 source it always did (so committed
		// sources and asset.create's output stay byte for byte), its cooked payload version 2 with a hole count of 0. The
		// readers refuse a count above the samples or other than the bits set, a padding bit set, a hole entry that is not 0 or
		// 1, and a version 1 payload or source with hole bits after it.
		TEST_CASE("HeightfieldData: a version 2 payload round-trips its holes, and a heightfield without holes writes version 1")
		{
			const HeightfieldData holed = MakeHoledRamp();
			REQUIRE(ValidateHeightfieldData(holed).has_value());
			CHECK(HasHeightfieldHoles(holed));
			CHECK(IsHeightfieldHole(holed, 1, 1));
			CHECK(IsHeightfieldHole(holed, 4, 4));
			CHECK_FALSE(IsHeightfieldHole(holed, 0, 0));
			CHECK_FALSE(IsHeightfieldHole(MakeRamp(), 1, 1));

			const Buffer payload = SerializeHeightfieldPayload(holed);
			// Version 1's 54 bytes, the count (3) and ceil(25 / 8) = 4 bytes of bits: samples 6, 13 and 24.
			REQUIRE(payload.size() == 54 + 4 + 4);
			CHECK(payload[54] == std::byte{ 3 });
			CHECK(payload[58] == std::byte{ 0x40 }); // bit 6
			CHECK(payload[59] == std::byte{ 0x20 }); // bit 13 is bit 5 of byte 1
			CHECK(payload[60] == std::byte{ 0x00 });
			CHECK(payload[61] == std::byte{ 0x01 }); // bit 24 is bit 0 of byte 3
			const Result<HeightfieldData> read = DeserializeHeightfieldPayload(payload);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			CHECK(read->Heights == holed.Heights);
			CHECK(read->Holes == holed.Holes);

			// The source of a holed heightfield is version 2; of one without holes, version 1, as before M54.
			const Buffer source = WriteHeightfieldSource(holed);
			CHECK(source[4] == std::byte{ 2 });
			REQUIRE(source.size() == 8 + payload.size());
			const Result<HeightfieldData> fromSource = ReadHeightfieldSource(source);
			REQUIRE_MESSAGE(fromSource.has_value(), fromSource.error().ToString());
			CHECK(fromSource->Holes == holed.Holes);
			const Buffer plain = WriteHeightfieldSource(MakeRamp());
			CHECK(plain[4] == std::byte{ 1 });
			CHECK(plain.size() == 8 + 54);
			HeightfieldData filled = holed;
			filled.Holes.assign(25, 0);
			CHECK_FALSE(HasHeightfieldHoles(filled));
			CHECK(WriteHeightfieldSource(filled) == plain);

			// The cooked payload is always version 2: a count of 0 and no bits without holes, read back with Holes empty.
			const Buffer plainPayload = SerializeHeightfieldPayload(MakeRamp());
			REQUIRE(plainPayload.size() == 54 + 4);
			const Result<HeightfieldData> plainRead = DeserializeHeightfieldPayload(plainPayload);
			REQUIRE(plainRead.has_value());
			CHECK(plainRead->Holes.empty());
			const Result<AssetRef<HeightfieldData>> cooked = LoadCookedHeightfield(CookHeightfield(holed, 1));
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			CHECK((*cooked)->Holes == holed.Holes);

			// Malformed hole sections.
			Buffer tooMany = payload;
			tooMany[54] = std::byte{ 26 };
			CHECK(DeserializeHeightfieldPayload(tooMany).error().GetCode() == ErrorCode::Parse);
			Buffer miscounted = payload;
			miscounted[54] = std::byte{ 2 };
			CHECK(DeserializeHeightfieldPayload(miscounted).error().GetCode() == ErrorCode::Parse);
			Buffer padding = payload;
			padding[61] = std::byte{ 0x03 }; // bit 25 is past the 25 samples
			padding[54] = std::byte{ 4 };
			CHECK(DeserializeHeightfieldPayload(padding).error().GetCode() == ErrorCode::Parse);
			Buffer truncated = payload;
			truncated.pop_back();
			CHECK(DeserializeHeightfieldPayload(truncated).error().GetCode() == ErrorCode::Parse);
			CHECK(DeserializeHeightfieldPayload(payload, 1).error().GetCode() == ErrorCode::Parse);
			CHECK(DeserializeHeightfieldPayload(payload, 3).error().GetCode() == ErrorCode::UnsupportedVersion);
			Buffer versionOne = source;
			versionOne[4] = std::byte{ 1 };
			CHECK(ReadHeightfieldSource(versionOne).error().GetCode() == ErrorCode::Parse);
			HeightfieldData notBits = holed;
			notBits.Holes[0] = 2;
			CHECK(ValidateHeightfieldData(notBits).error().GetCode() == ErrorCode::Validation);
			HeightfieldData shortHoles = holed;
			shortHoles.Holes.pop_back();
			CHECK(ValidateHeightfieldData(shortHoles).error().GetCode() == ErrorCode::Validation);
		}
	}

}
