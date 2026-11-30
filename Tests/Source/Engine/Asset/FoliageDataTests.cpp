#include "TestsPCH.h"

#include "Engine/Asset/FoliageData.h"

#include "Engine/Asset/AssetLoaderRegistry.h"
#include "Engine/Asset/CookedFormat.h"
#include "Engine/AssetPipeline/Importers/FoliageImporter.h"
#include "Engine/Core/Random.h"
#include "Support/Fuzz.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

// Foliage instances (M49, Docs/Decisions/0068-m49-scatter.md decision 3A): the format version 1, its source file, its
// canonical order and the fuzz target.

namespace Engine {

	namespace {

		// An instance at (x, y, z), yawed by `turn` of a full turn, of scale `scale`.
		FoliageInstance MakeInstance(float x, float y, float z, double turn = 0.0, float scale = 1.0f)
		{
			const double half = turn * 3.141592653589793;
			FoliageInstance instance;
			instance.Position = glm::vec3(x, y, z);
			instance.Rotation = EncodeFoliageRotation(glm::dquat(std::cos(half), 0.0, std::sin(half), 0.0));
			instance.Scale = scale;
			return instance;
		}

		// Two layers across three cells, the second layer empty, a third layer of one instance, in canonical order.
		FoliageData MakeSet()
		{
			FoliageData foliage;
			foliage.Layers.resize(3);
			foliage.Layers[0] = { MakeInstance(1.0f, 2.0f, 3.0f, 0.25), MakeInstance(5.0f, 0.5f, 3.0f), MakeInstance(40.0f, 1.0f, 2.0f, 0.5, 2.0f),
				MakeInstance(-3.0f, 0.0f, 70.0f) };
			foliage.Layers[2] = { MakeInstance(10.0f, 4.0f, 10.0f, 0.75, 0.5f) };
			CanonicalizeFoliageData(foliage);
			return foliage;
		}

		void SetU32(Buffer& bytes, size_t offset, uint32_t value)
		{
			for (size_t index = 0; index < 4; ++index)
				bytes[offset + index] = static_cast<std::byte>((value >> (8 * index)) & 0xFFU);
		}

		void SetF32(Buffer& bytes, size_t offset, float value)
		{
			SetU32(bytes, offset, std::bit_cast<uint32_t>(value));
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("FoliageData: the artifact names its type and format version, its loader is registered and its importer cooks the source unchanged")
		{
			CHECK(FoliageData::StaticType == AssetType::Foliage);
			CHECK(FoliageData::FormatVersion == 1);
			CHECK(GetCookedFormatVersion(AssetType::Foliage) == FoliageData::FormatVersion);
			AssetLoaderRegistry loaders;
			RegisterBuiltinLoaders(loaders);
			REQUIRE(loaders.Find(AssetType::Foliage) != nullptr);
			const std::byte payload[1] = {};
			const Result<AssetRef<FoliageData>> newer = LoadCookedFoliage(WriteCookedArtifact(AssetType::Foliage, FoliageData::FormatVersion + 1, 1, payload));
			REQUIRE_FALSE(newer.has_value());
			CHECK(newer.error().GetCode() == ErrorCode::UnsupportedVersion);
			const FoliageImporter importer;
			CHECK(importer.GetId() == "Foliage");
			CHECK(importer.GetVersion() == 1);
			CHECK(importer.GetMainType() == AssetType::Foliage);
			REQUIRE(importer.GetExtensions().size() == 1);
			CHECK(importer.GetExtensions()[0] == ".foliage");
			CHECK(importer.GetSettingsTypeName().empty());
			// An empty set: no layer, the 4-byte payload.
			const FoliageData empty;
			CHECK(SerializeFoliagePayload(empty).size() == 4);
			CHECK(WriteFoliageSource(empty).size() == 12);
			// A cell is 32 m, as the render static set's.
			CHECK(FoliageCellSize == 32.0f);
			CHECK(GetFoliageCell(glm::vec3(31.999f, 0.0f, 32.0f)) == glm::ivec2(0, 1));
			CHECK(GetFoliageCell(glm::vec3(-0.001f, 5.0f, -32.0f)) == glm::ivec2(-1, -1));
		}

		TEST_CASE("FoliageData: a payload reads back equal, and equal instance sets write equal bytes")
		{
			const FoliageData set = MakeSet();
			REQUIRE(ValidateFoliageData(set).has_value());
			const Buffer payload = SerializeFoliagePayload(set);
			const Result<FoliageData> read = DeserializeFoliagePayload(payload);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			CHECK(read->Layers == set.Layers);
			const Result<FoliageData> source = ReadFoliageSource(WriteFoliageSource(set));
			REQUIRE_MESSAGE(source.has_value(), source.error().ToString());
			CHECK(source->Layers == set.Layers);
			const Result<AssetRef<FoliageData>> cooked = LoadCookedFoliage(CookFoliage(set, FoliageImporter::Version));
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			CHECK((*cooked)->Layers == set.Layers);

			// The same instances in any order, with trailing empty layers, canonicalize to the same bytes.
			FoliageData shuffled;
			shuffled.Layers = set.Layers;
			std::ranges::reverse(shuffled.Layers[0]);
			shuffled.Layers.resize(6);
			CanonicalizeFoliageData(shuffled);
			CHECK(shuffled.Layers.size() == 3);
			CHECK(SerializeFoliagePayload(shuffled) == payload);
			// The order is by cell first: the instance at x -3 (cell -1) leads, the one at x 40 (cell 1) follows those of cell 0.
			REQUIRE(set.Layers[0].size() == 4);
			CHECK(set.Layers[0][0].Position.x == -3.0f);
			CHECK(set.Layers[0][3].Position.x == 40.0f);
			// -0 sorts before +0, so they never compare equal.
			CHECK(IsFoliageInstanceBefore(MakeInstance(-0.0f, 0.0f, 1.0f), MakeInstance(0.0f, 0.0f, 1.0f)));
			CHECK_FALSE(IsFoliageInstanceBefore(MakeInstance(0.0f, 0.0f, 1.0f), MakeInstance(-0.0f, 0.0f, 1.0f)));
			// A rotation encodes as a unit snorm quaternion with w >= 0 and decodes back within the rounding.
			const glm::dquat turned(-0.5, 0.5, -0.5, 0.5);
			const std::array<int16_t, 4> encoded = EncodeFoliageRotation(turned);
			CHECK(encoded[3] >= 0);
			const glm::dquat decoded = DecodeFoliageRotation(encoded);
			CHECK(std::abs(decoded.w - 0.5) < 1.0e-4);
			CHECK(std::abs(decoded.x + 0.5) < 1.0e-4);
		}

		TEST_CASE("FoliageData: a payload out of order, with a non-finite instance or past its limits is refused")
		{
			const FoliageData set = MakeSet();
			const Buffer payload = SerializeFoliagePayload(set);
			// Layer 0 holds four instances from offset 8 (LayerCount, then Count), 24 bytes each.
			constexpr size_t FirstInstance = 8;
			constexpr size_t InstanceBytes = 24;

			Buffer swapped = payload;
			std::swap_ranges(swapped.begin() + FirstInstance, swapped.begin() + FirstInstance + InstanceBytes, swapped.begin() + FirstInstance + InstanceBytes);
			CHECK(DeserializeFoliagePayload(swapped).error().GetCode() == ErrorCode::Validation);

			for (const float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 2.0e6f })
			{
				CAPTURE(bad);
				Buffer position = payload;
				SetF32(position, FirstInstance + 4, bad);
				CHECK(DeserializeFoliagePayload(position).error().GetCode() == ErrorCode::Validation);
			}
			for (const float scale : { 0.0f, -1.0f, MaxFoliageScale * 2.0f, std::numeric_limits<float>::quiet_NaN() })
			{
				CAPTURE(scale);
				Buffer scaled = payload;
				SetF32(scaled, FirstInstance + 20, scale);
				CHECK(DeserializeFoliagePayload(scaled).error().GetCode() == ErrorCode::Validation);
			}
			// A rotation whose w is negative, or that is not a unit quaternion.
			Buffer negative = payload;
			negative[FirstInstance + 18] = std::byte{ 0x01 };
			negative[FirstInstance + 19] = std::byte{ 0x80 };
			CHECK(DeserializeFoliagePayload(negative).error().GetCode() == ErrorCode::Validation);
			Buffer zero = payload;
			std::fill(zero.begin() + FirstInstance + 12, zero.begin() + FirstInstance + 20, std::byte{ 0 });
			CHECK(DeserializeFoliagePayload(zero).error().GetCode() == ErrorCode::Validation);

			// Counts past their limits, a truncated payload and trailing bytes, before anything is allocated.
			Buffer layers = payload;
			SetU32(layers, 0, MaxFoliageLayers + 1);
			CHECK(DeserializeFoliagePayload(layers).error().GetCode() == ErrorCode::Parse);
			Buffer instances = payload;
			SetU32(instances, 4, MaxFoliageInstances + 1);
			CHECK(DeserializeFoliagePayload(instances).error().GetCode() == ErrorCode::Parse);
			Buffer huge = payload;
			SetU32(huge, 4, 0xFFFFFFFFu);
			CHECK(DeserializeFoliagePayload(huge).error().GetCode() == ErrorCode::Parse);
			Buffer unbacked = payload;
			SetU32(unbacked, 4, 1000);
			CHECK(DeserializeFoliagePayload(unbacked).error().GetCode() == ErrorCode::Parse);
			Buffer truncated = payload;
			truncated.pop_back();
			CHECK(DeserializeFoliagePayload(truncated).error().GetCode() == ErrorCode::Parse);
			Buffer trailing = payload;
			trailing.push_back(std::byte{ 0 });
			CHECK(DeserializeFoliagePayload(trailing).error().GetCode() == ErrorCode::Parse);
			FoliageData tooMany;
			tooMany.Layers.assign(MaxFoliageLayers + 1, {});
			CHECK(ValidateFoliageData(tooMany).error().GetCode() == ErrorCode::Validation);

			// The source names its format and version first.
			const Buffer source = WriteFoliageSource(set);
			CHECK(source[0] == std::byte{ 'E' });
			CHECK(source[3] == std::byte{ 'L' });
			CHECK(source[4] == std::byte{ 1 });
			Buffer magic = source;
			magic[1] = std::byte{ 'X' };
			CHECK(ReadFoliageSource(magic).error().GetCode() == ErrorCode::Parse);
			Buffer version = source;
			version[4] = std::byte{ 2 };
			CHECK(ReadFoliageSource(version).error().GetCode() == ErrorCode::UnsupportedVersion);
			CHECK(ReadFoliageSource(std::span(source).first(6)).error().GetCode() == ErrorCode::Parse);
		}

		// The fuzz target FoliageData (Tests/Data/Fuzz/Targets.json): the payload and the source file in turn; whatever the
		// reader accepts is a valid, canonical instance set.
		TEST_CASE("FoliageData: 10,000 seeded mutations of a payload and of a source file never crash" * doctest::test_suite(Test::FuzzSuite))
		{
			const FoliageData set = MakeSet();
			const Buffer payload = SerializeFoliagePayload(set);
			const Buffer source = WriteFoliageSource(set);
			REQUIRE(DeserializeFoliagePayload(payload).has_value());
			REQUIRE(ReadFoliageSource(source).has_value());
			const Test::FuzzRun run = Test::RunFuzzCase(0xF011, 10000, [&payload, &source](Random& random, uint64_t index)
			{
				const bool isSource = index % 2 == 1;
				Buffer mutated = isSource ? source : payload;
				Test::MutateBytes(mutated, random);
				const Result<FoliageData> read = isSource ? ReadFoliageSource(mutated) : DeserializeFoliagePayload(mutated);
				if (!read.has_value())
					return false;
				CHECK(ValidateFoliageData(*read).has_value());
				CHECK(SerializeFoliagePayload(*read).size() + (isSource ? 8 : 0) == mutated.size());
				return true;
			});
			if (Test::IsFuzzSample(run.Range))
				CHECK(run.Counts.Rejected > 0);
		}
	}

}
