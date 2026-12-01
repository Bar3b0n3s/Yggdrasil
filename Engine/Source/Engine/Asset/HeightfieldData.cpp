#include "EnginePCH.h"
#include "Engine/Asset/HeightfieldData.h"

#include "Engine/Asset/CookedFormat.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/BinaryReader.h"
#include "Engine/Core/BinaryWriter.h"

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

// The heightfield's formats (HeightfieldData.h; Docs/Decisions/0037-m26-contract.md decision 20): the artifact wrappers and
// the flat heightfield are the contract's, the payload, the validation and the source reader and writer stream T-A's; M54
// (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3B) adds the holes and the payload's version 2.

namespace Engine {

	namespace Utils {

		// The source header's size: the magic and the uint32 version.
		constexpr size_t HeightfieldSourceHeaderBytes = HeightfieldSourceMagic.size() + sizeof(uint32_t);

		[[nodiscard]] static constexpr bool IsHeightfieldResolutionInRange(uint32_t resolution)
		{
			return resolution >= MinHeightfieldResolution && resolution <= MaxHeightfieldResolution;
		}

		// M54: the bytes of a version 2 payload's hole bits for `samples` samples.
		[[nodiscard]] static constexpr size_t GetHoleBitBytes(size_t samples)
		{
			return (samples + 7) / 8;
		}

	}

	HeightfieldData MakeFlatHeightfield(uint32_t resolution, uint16_t height)
	{
		ENGINE_CORE_ASSERT(resolution >= MinHeightfieldResolution && resolution <= MaxHeightfieldResolution, "A heightfield of {} samples a side",
			resolution);
		HeightfieldData heightfield;
		heightfield.Resolution = resolution;
		heightfield.Heights.assign(static_cast<size_t>(resolution) * resolution, height);
		return heightfield;
	}

	bool HasHeightfieldHoles(const HeightfieldData& heightfield)
	{
		return std::ranges::any_of(heightfield.Holes, [](uint8_t hole)
		{
			return hole != 0;
		});
	}

	bool IsHeightfieldHole(const HeightfieldData& heightfield, uint32_t x, uint32_t z)
	{
		ENGINE_CORE_ASSERT(x < heightfield.Resolution && z < heightfield.Resolution, "Sample ({}, {}) of a heightfield of {} samples a side", x, z,
			heightfield.Resolution);
		if (heightfield.Holes.empty())
			return false;
		const size_t index = x + static_cast<size_t>(heightfield.Resolution) * z;
		ENGINE_CORE_ASSERT(index < heightfield.Holes.size(), "A heightfield of {} samples a side holds {} hole entries", heightfield.Resolution,
			heightfield.Holes.size());
		return heightfield.Holes[index] != 0;
	}

	Status ValidateHeightfieldData(const HeightfieldData& heightfield)
	{
		if (!Utils::IsHeightfieldResolutionInRange(heightfield.Resolution))
		{
			return MakeError(ErrorCode::Validation, "the heightfield is {} samples a side, outside [{}, {}]", heightfield.Resolution, MinHeightfieldResolution,
				MaxHeightfieldResolution);
		}
		const size_t expected = static_cast<size_t>(heightfield.Resolution) * heightfield.Resolution;
		if (heightfield.Heights.size() != expected)
		{
			return MakeError(ErrorCode::Validation, "the heightfield holds {} samples; {} samples a side need {}", heightfield.Heights.size(),
				heightfield.Resolution, expected);
		}
		if (!heightfield.Holes.empty() && heightfield.Holes.size() != expected)
		{
			return MakeError(ErrorCode::Validation, "the heightfield holds {} hole entries; {} samples a side need none or {}", heightfield.Holes.size(),
				heightfield.Resolution, expected);
		}
		const auto notBit = std::ranges::find_if(heightfield.Holes, [](uint8_t hole)
		{
			return hole > 1;
		});
		if (notBit != heightfield.Holes.end())
		{
			return MakeError(ErrorCode::Validation, "the heightfield's hole entry {} is {}, not 0 or 1", std::distance(heightfield.Holes.begin(), notBit),
				*notBit);
		}
		return {};
	}

	Buffer SerializeHeightfieldPayload(const HeightfieldData& heightfield, uint16_t version)
	{
		ENGINE_CORE_ASSERT(ValidateHeightfieldData(heightfield).has_value(), "SerializeHeightfieldPayload needs a heightfield that passes ValidateHeightfieldData");
		ENGINE_CORE_ASSERT(version == 1 || version == 2, "A heightfield payload of version {}", version);
		ENGINE_CORE_ASSERT(version == 2 || !HasHeightfieldHoles(heightfield), "A heightfield payload of version 1 holds no hole");

		BinaryWriter writer;
		writer.WriteU32(heightfield.Resolution);
		writer.WriteArray(std::span<const uint16_t>(heightfield.Heights));
		if (version == 1)
			return writer.TakeBuffer();
		const uint32_t holeCount = static_cast<uint32_t>(std::ranges::count_if(heightfield.Holes, [](uint8_t hole)
		{
			return hole != 0;
		}));
		writer.WriteU32(holeCount);
		if (holeCount != 0)
		{
			std::vector<uint8_t> bits(Utils::GetHoleBitBytes(heightfield.Holes.size()), 0);
			for (size_t index = 0; index < heightfield.Holes.size(); ++index)
			{
				if (heightfield.Holes[index] != 0)
					bits[index / 8] = static_cast<uint8_t>(bits[index / 8] | (1U << (index % 8)));
			}
			writer.WriteArray(std::span<const uint8_t>(bits));
		}
		return writer.TakeBuffer();
	}

	Result<HeightfieldData> DeserializeHeightfieldPayload(std::span<const std::byte> payload, uint16_t version)
	{
		if (version != 1 && version != 2)
			return MakeError(ErrorCode::UnsupportedVersion, "heightfield payload version {}; this build reads versions 1 and 2", version);
		BinaryReader reader(payload);
		ENGINE_TRY_ASSIGN(const uint32_t resolution, reader.ReadU32());
		if (!Utils::IsHeightfieldResolutionInRange(resolution))
		{
			return MakeError(ErrorCode::Parse, "heightfield payload: the resolution {} is outside [{}, {}]", resolution, MinHeightfieldResolution,
				MaxHeightfieldResolution);
		}
		// At most 1025^2 samples of 2 bytes: the product cannot overflow, and it is checked against the bytes left before the
		// samples are allocated.
		const uint64_t sampleCount = static_cast<uint64_t>(resolution) * resolution;
		if (sampleCount * sizeof(uint16_t) > reader.GetRemaining())
		{
			return MakeError(ErrorCode::Parse, "heightfield payload: {} samples a side need {} bytes, but {} follow at offset {}", resolution,
				sampleCount * sizeof(uint16_t), reader.GetRemaining(), reader.GetPosition());
		}
		HeightfieldData heightfield;
		heightfield.Resolution = resolution;
		ENGINE_TRY_ASSIGN(heightfield.Heights, reader.ReadArray<uint16_t>(static_cast<size_t>(sampleCount)));
		if (version == 2)
		{
			ENGINE_TRY_ASSIGN(const uint32_t holeCount, WithContext(reader.ReadU32(), "in a heightfield payload's hole count"));
			if (holeCount > sampleCount)
				return MakeError(ErrorCode::Parse, "heightfield payload: {} holes in {} samples", holeCount, sampleCount);
			if (holeCount != 0)
			{
				const size_t bitBytes = Utils::GetHoleBitBytes(static_cast<size_t>(sampleCount));
				ENGINE_TRY_ASSIGN(const std::vector<uint8_t> bits, WithContext(reader.ReadArray<uint8_t>(bitBytes), "in a heightfield payload's hole bits"));
				heightfield.Holes.assign(static_cast<size_t>(sampleCount), 0);
				uint64_t set = 0;
				for (size_t index = 0; index < bits.size() * 8; ++index)
				{
					if (((static_cast<uint32_t>(bits[index / 8]) >> (index % 8)) & 1U) == 0)
						continue;
					if (index >= sampleCount)
						return MakeError(ErrorCode::Parse, "heightfield payload: hole bit {} is past the {} samples", index, sampleCount);
					heightfield.Holes[index] = 1;
					++set;
				}
				if (set != holeCount)
					return MakeError(ErrorCode::Parse, "heightfield payload: the hole count is {}, but {} hole bits are set", holeCount, set);
			}
		}
		if (!reader.IsAtEnd())
			return MakeError(ErrorCode::Parse, "heightfield payload has {} trailing bytes after offset {}", reader.GetRemaining(), reader.GetPosition());
		ENGINE_TRY(WithContext(ValidateHeightfieldData(heightfield), "in a heightfield payload"));
		return heightfield;
	}

	Buffer WriteHeightfieldSource(const HeightfieldData& heightfield)
	{
		const uint16_t version = HasHeightfieldHoles(heightfield) ? HeightfieldData::FormatVersion : uint16_t{ 1 };
		const Buffer payload = SerializeHeightfieldPayload(heightfield, version);
		BinaryWriter writer;
		writer.WriteBytes(std::as_bytes(std::span(HeightfieldSourceMagic)));
		writer.WriteU32(version);
		writer.WriteBytes(payload);
		return writer.TakeBuffer();
	}

	Result<HeightfieldData> ReadHeightfieldSource(std::span<const std::byte> source)
	{
		BinaryReader reader(source);
		const Result<std::span<const std::byte>> magic = reader.ReadBytes(HeightfieldSourceMagic.size());
		if (!magic.has_value() || !std::ranges::equal(*magic, std::as_bytes(std::span(HeightfieldSourceMagic))))
		{
			return MakeError(ErrorCode::Parse, "not a heightfield source: it does not start with the magic \"EHFD\" ({} bytes)", source.size());
		}
		ENGINE_TRY_ASSIGN(const uint32_t version, WithContext(reader.ReadU32(), "in the heightfield source's header"));
		if (version != 1 && version != HeightfieldData::FormatVersion)
		{
			return std::unexpected(Error(ErrorCode::UnsupportedVersion,
				std::format("heightfield source version {}; this build reads versions 1 to {}", version, HeightfieldData::FormatVersion))
					.WithHint("write the heightfield again with this engine (terrain.importHeightmap or asset.create)"));
		}
		return DeserializeHeightfieldPayload(source.subspan(Utils::HeightfieldSourceHeaderBytes), static_cast<uint16_t>(version));
	}

	Buffer CookHeightfield(const HeightfieldData& heightfield, uint32_t importerVersion)
	{
		const Buffer payload = SerializeHeightfieldPayload(heightfield);
		return WriteCookedArtifact(AssetType::Heightfield, HeightfieldData::FormatVersion, importerVersion, payload);
	}

	Result<AssetRef<HeightfieldData>> LoadCookedHeightfield(std::span<const std::byte> cooked)
	{
		ENGINE_TRY_ASSIGN(const CookedArtifactView artifact, ReadCookedArtifact(cooked, AssetType::Heightfield, HeightfieldData::FormatVersion));
		ENGINE_TRY_ASSIGN(HeightfieldData heightfield, DeserializeHeightfieldPayload(artifact.Payload));
		return AssetRef<HeightfieldData>(CreateRef<HeightfieldData>(std::move(heightfield)));
	}

}
