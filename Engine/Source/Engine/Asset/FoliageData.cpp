#include "EnginePCH.h"
#include "Engine/Asset/FoliageData.h"

#include "Engine/Asset/CookedFormat.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/BinaryReader.h"
#include "Engine/Core/BinaryWriter.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <tuple>
#include <utility>

// The foliage instances' formats (FoliageData.h; Docs/Decisions/0068-m49-scatter.md decision 3A).

namespace Engine {

	namespace Utils {

		// The source header's size: the magic and the uint32 version.
		constexpr size_t FoliageSourceHeaderBytes = FoliageSourceMagic.size() + sizeof(uint32_t);
		// An instance's bytes in the payload: f32x3, i16x4, f32.
		constexpr size_t FoliageInstanceRecordBytes = 3 * sizeof(float) + 4 * sizeof(int16_t) + sizeof(float);
		static_assert(FoliageInstanceRecordBytes == sizeof(FoliageInstance));

		// A float's bits mapped to an unsigned key in IEEE order (-0 before +0): flipped when negative, else with the sign set.
		[[nodiscard]] static constexpr uint32_t GetOrderedBits(float value)
		{
			const uint32_t bits = std::bit_cast<uint32_t>(value);
			return (bits & 0x80000000u) != 0 ? ~bits : (bits | 0x80000000u);
		}

		[[nodiscard]] static bool IsCoordinateInRange(float value)
		{
			return std::isfinite(value) && std::abs(value) <= MaxFoliageCoordinate;
		}

		[[nodiscard]] static double GetRotationLengthSquared(const std::array<int16_t, 4>& rotation)
		{
			double sum = 0.0;
			for (const int16_t component : rotation)
			{
				const double value = static_cast<double>(component) / static_cast<double>(FoliageRotationScale);
				sum += value * value;
			}
			return sum;
		}

		// The first violation of the instance's own invariants, or an empty string.
		[[nodiscard]] static Status ValidateInstance(const FoliageInstance& instance, size_t layer, size_t index)
		{
			const glm::vec3 position = instance.Position;
			if (!IsCoordinateInRange(position.x) || !IsCoordinateInRange(position.y) || !IsCoordinateInRange(position.z))
			{
				return MakeError(ErrorCode::Validation, "instance {} of layer {} stands at ({}, {}, {}), not finite within {} m of the terrain's origin", index, layer,
					position.x, position.y, position.z, MaxFoliageCoordinate);
			}
			if (instance.Rotation[3] < 0)
				return MakeError(ErrorCode::Validation, "instance {} of layer {} has a rotation whose w is {}, below 0", index, layer, instance.Rotation[3]);
			const double lengthSquared = GetRotationLengthSquared(instance.Rotation);
			if (std::abs(lengthSquared - 1.0) > FoliageRotationTolerance)
			{
				return MakeError(ErrorCode::Validation, "instance {} of layer {} has a rotation of squared length {}, not a unit quaternion", index, layer,
					lengthSquared);
			}
			if (!std::isfinite(instance.Scale) || !(instance.Scale > 0.0f) || instance.Scale > MaxFoliageScale)
				return MakeError(ErrorCode::Validation, "instance {} of layer {} has the scale {}, outside (0, {}]", index, layer, instance.Scale, MaxFoliageScale);
			return {};
		}

	}

	glm::ivec2 GetFoliageCell(glm::vec3 position)
	{
		ENGINE_CORE_ASSERT(Utils::IsCoordinateInRange(position.x) && Utils::IsCoordinateInRange(position.z), "a foliage instance at ({}, {}) has no cell",
			position.x, position.z);
		const double size = static_cast<double>(FoliageCellSize);
		return glm::ivec2(static_cast<int32_t>(std::floor(static_cast<double>(position.x) / size)),
			static_cast<int32_t>(std::floor(static_cast<double>(position.z) / size)));
	}

	bool IsFoliageInstanceBefore(const FoliageInstance& left, const FoliageInstance& right)
	{
		const glm::ivec2 leftCell = GetFoliageCell(left.Position);
		const glm::ivec2 rightCell = GetFoliageCell(right.Position);
		const auto key = [](const FoliageInstance& instance, glm::ivec2 cell)
		{
			return std::make_tuple(cell.x, cell.y, Utils::GetOrderedBits(instance.Position.x), Utils::GetOrderedBits(instance.Position.z),
				Utils::GetOrderedBits(instance.Position.y), instance.Rotation[0], instance.Rotation[1], instance.Rotation[2], instance.Rotation[3],
				Utils::GetOrderedBits(instance.Scale));
		};
		return key(left, leftCell) < key(right, rightCell);
	}

	void CanonicalizeFoliageData(FoliageData& foliage)
	{
		for (std::vector<FoliageInstance>& layer : foliage.Layers)
			std::ranges::sort(layer, &IsFoliageInstanceBefore);
		while (!foliage.Layers.empty() && foliage.Layers.back().empty())
			foliage.Layers.pop_back();
	}

	size_t CountFoliageInstances(const FoliageData& foliage)
	{
		size_t count = 0;
		for (const std::vector<FoliageInstance>& layer : foliage.Layers)
			count += layer.size();
		return count;
	}

	std::vector<std::vector<FoliageCellRange>> GetFoliageCellRanges(const FoliageData& foliage)
	{
		std::vector<std::vector<FoliageCellRange>> layers(foliage.Layers.size());
		for (size_t layer = 0; layer < foliage.Layers.size(); ++layer)
		{
			const std::vector<FoliageInstance>& instances = foliage.Layers[layer];
			std::vector<FoliageCellRange>& ranges = layers[layer];
			for (uint32_t index = 0; index < instances.size(); ++index)
			{
				const glm::ivec2 key = GetFoliageCell(instances[index].Position);
				if (ranges.empty() || ranges.back().Key != key)
					ranges.push_back(FoliageCellRange{ .Key = key, .First = index, .Count = 0 });
				++ranges.back().Count;
			}
		}
		return layers;
	}

	std::array<int16_t, 4> EncodeFoliageRotation(const glm::dquat& rotation)
	{
		const double length = std::sqrt(rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z + rotation.w * rotation.w);
		ENGINE_CORE_ASSERT(length > 0.0 && std::isfinite(length), "EncodeFoliageRotation is given a rotation of length {}", length);
		const double sign = rotation.w < 0.0 ? -1.0 : 1.0;
		const auto encode = [length, sign](double component)
		{
			const double value = std::clamp(sign * component / length, -1.0, 1.0) * static_cast<double>(FoliageRotationScale);
			return static_cast<int16_t>(std::nearbyint(value));
		};
		return { encode(rotation.x), encode(rotation.y), encode(rotation.z), encode(rotation.w) };
	}

	glm::dquat DecodeFoliageRotation(const std::array<int16_t, 4>& rotation)
	{
		const double scale = static_cast<double>(FoliageRotationScale);
		const double x = static_cast<double>(rotation[0]) / scale;
		const double y = static_cast<double>(rotation[1]) / scale;
		const double z = static_cast<double>(rotation[2]) / scale;
		const double w = static_cast<double>(rotation[3]) / scale;
		const double length = std::sqrt(x * x + y * y + z * z + w * w);
		ENGINE_CORE_ASSERT(length > 0.0, "DecodeFoliageRotation is given a zero rotation");
		return glm::dquat(w / length, x / length, y / length, z / length);
	}

	glm::mat4 GetFoliageInstanceMatrix(const FoliageInstance& instance)
	{
		const glm::dquat decoded = DecodeFoliageRotation(instance.Rotation);
		const glm::quat rotation(static_cast<float>(decoded.w), static_cast<float>(decoded.x), static_cast<float>(decoded.y), static_cast<float>(decoded.z));
		const glm::mat3 basis = glm::mat3_cast(rotation);
		glm::mat4 local(1.0f);
		local[0] = glm::vec4(basis[0] * instance.Scale, 0.0f);
		local[1] = glm::vec4(basis[1] * instance.Scale, 0.0f);
		local[2] = glm::vec4(basis[2] * instance.Scale, 0.0f);
		local[3] = glm::vec4(instance.Position, 1.0f);
		return local;
	}

	Status ValidateFoliageData(const FoliageData& foliage)
	{
		if (foliage.Layers.size() > MaxFoliageLayers)
			return MakeError(ErrorCode::Validation, "the instances hold {} layers, more than the {} a Foliage has", foliage.Layers.size(), MaxFoliageLayers);
		const size_t count = CountFoliageInstances(foliage);
		if (count > MaxFoliageInstances)
			return MakeError(ErrorCode::Validation, "the asset holds {} instances, more than its {}", count, MaxFoliageInstances);
		for (size_t layer = 0; layer < foliage.Layers.size(); ++layer)
		{
			const std::vector<FoliageInstance>& instances = foliage.Layers[layer];
			for (size_t index = 0; index < instances.size(); ++index)
			{
				ENGINE_TRY(Utils::ValidateInstance(instances[index], layer, index));
				if (index > 0 && IsFoliageInstanceBefore(instances[index], instances[index - 1]))
				{
					return MakeError(ErrorCode::Validation, "instance {} of layer {} comes before instance {} in canonical order (by cell, then position)", index,
						layer, index - 1);
				}
			}
		}
		return {};
	}

	Buffer SerializeFoliagePayload(const FoliageData& foliage)
	{
		ENGINE_CORE_ASSERT(ValidateFoliageData(foliage).has_value(), "SerializeFoliagePayload needs instances that pass ValidateFoliageData");

		BinaryWriter writer;
		writer.WriteU32(static_cast<uint32_t>(foliage.Layers.size()));
		for (const std::vector<FoliageInstance>& layer : foliage.Layers)
		{
			writer.WriteU32(static_cast<uint32_t>(layer.size()));
			for (const FoliageInstance& instance : layer)
			{
				writer.WriteF32(instance.Position.x);
				writer.WriteF32(instance.Position.y);
				writer.WriteF32(instance.Position.z);
				for (const int16_t component : instance.Rotation)
					writer.WriteI16(component);
				writer.WriteF32(instance.Scale);
			}
		}
		return writer.TakeBuffer();
	}

	Result<FoliageData> DeserializeFoliagePayload(std::span<const std::byte> payload)
	{
		BinaryReader reader(payload);
		ENGINE_TRY_ASSIGN(const uint32_t layerCount, reader.ReadU32());
		if (layerCount > MaxFoliageLayers)
			return MakeError(ErrorCode::Parse, "foliage payload: {} layers, more than the {} a Foliage has", layerCount, MaxFoliageLayers);
		FoliageData foliage;
		foliage.Layers.resize(layerCount);
		uint64_t total = 0;
		for (uint32_t layer = 0; layer < layerCount; ++layer)
		{
			ENGINE_TRY_ASSIGN(const uint32_t count, WithContext(reader.ReadU32(), std::format("in layer {} of a foliage payload", layer)));
			total += count;
			if (total > MaxFoliageInstances)
				return MakeError(ErrorCode::Parse, "foliage payload: layer {} takes the instances past the {} an asset holds", layer, MaxFoliageInstances);
			if (static_cast<uint64_t>(count) * Utils::FoliageInstanceRecordBytes > reader.GetRemaining())
			{
				return MakeError(ErrorCode::Parse, "foliage payload: layer {} declares {} instances, more than the {} bytes left at offset {} hold", layer, count,
					reader.GetRemaining(), reader.GetPosition());
			}
			std::vector<FoliageInstance>& instances = foliage.Layers[layer];
			instances.resize(count);
			for (FoliageInstance& instance : instances)
			{
				ENGINE_TRY_ASSIGN(instance.Position.x, reader.ReadF32());
				ENGINE_TRY_ASSIGN(instance.Position.y, reader.ReadF32());
				ENGINE_TRY_ASSIGN(instance.Position.z, reader.ReadF32());
				for (int16_t& component : instance.Rotation)
				{
					ENGINE_TRY_ASSIGN(component, reader.ReadI16());
				}
				ENGINE_TRY_ASSIGN(instance.Scale, reader.ReadF32());
			}
		}
		if (!reader.IsAtEnd())
			return MakeError(ErrorCode::Parse, "foliage payload has {} trailing bytes after offset {}", reader.GetRemaining(), reader.GetPosition());
		ENGINE_TRY(WithContext(ValidateFoliageData(foliage), "in a foliage payload"));
		return foliage;
	}

	Buffer WriteFoliageSource(const FoliageData& foliage)
	{
		const Buffer payload = SerializeFoliagePayload(foliage);
		BinaryWriter writer;
		writer.WriteBytes(std::as_bytes(std::span(FoliageSourceMagic)));
		writer.WriteU32(FoliageData::FormatVersion);
		writer.WriteBytes(payload);
		return writer.TakeBuffer();
	}

	Result<FoliageData> ReadFoliageSource(std::span<const std::byte> source)
	{
		BinaryReader reader(source);
		const Result<std::span<const std::byte>> magic = reader.ReadBytes(FoliageSourceMagic.size());
		if (!magic.has_value() || !std::ranges::equal(*magic, std::as_bytes(std::span(FoliageSourceMagic))))
			return MakeError(ErrorCode::Parse, "not a foliage source: it does not start with the magic \"EFOL\" ({} bytes)", source.size());
		ENGINE_TRY_ASSIGN(const uint32_t version, WithContext(reader.ReadU32(), "in the foliage source's header"));
		if (version != FoliageData::FormatVersion)
		{
			return std::unexpected(Error(ErrorCode::UnsupportedVersion,
				std::format("foliage source version {}; this build reads version {}", version, FoliageData::FormatVersion))
					.WithHint("write the instances again with this engine (foliage.edit or asset.create)"));
		}
		return DeserializeFoliagePayload(source.subspan(Utils::FoliageSourceHeaderBytes));
	}

	Buffer CookFoliage(const FoliageData& foliage, uint32_t importerVersion)
	{
		const Buffer payload = SerializeFoliagePayload(foliage);
		return WriteCookedArtifact(AssetType::Foliage, FoliageData::FormatVersion, importerVersion, payload);
	}

	Result<AssetRef<FoliageData>> LoadCookedFoliage(std::span<const std::byte> cooked)
	{
		ENGINE_TRY_ASSIGN(const CookedArtifactView artifact, ReadCookedArtifact(cooked, AssetType::Foliage, FoliageData::FormatVersion));
		ENGINE_TRY_ASSIGN(FoliageData foliage, DeserializeFoliagePayload(artifact.Payload));
		return AssetRef<FoliageData>(CreateRef<FoliageData>(std::move(foliage)));
	}

}
