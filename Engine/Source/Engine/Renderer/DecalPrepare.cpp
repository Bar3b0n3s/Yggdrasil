#include "EnginePCH.h"
#include "Engine/Renderer/DecalPrepare.h"

#include "Engine/Core/Aabb.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Renderer/RenderPrepare.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <utility>

// The decals' preparation on the CPU (DecalPrepare.h; M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3E).

namespace Engine {

	// The shaders' DecalRecord::Affect bits (Shared/DecalConstants.h) are DecalAffect's.
	static_assert(DecalAffectBaseColorBit == std::to_underlying(DecalAffect::BaseColor) && DecalAffectNormalBit == std::to_underlying(DecalAffect::Normal)
		&& DecalAffectRoughnessBit == std::to_underlying(DecalAffect::Roughness) && DecalAffectEmissiveBit == std::to_underlying(DecalAffect::Emissive));

	namespace Utils {

		// The unit box every decal's World maps onto its box.
		constexpr Aabb UnitDecalBox{ .Min = glm::vec3(-0.5f), .Max = glm::vec3(0.5f) };

		static bool IsFiniteMatrix(const glm::mat4& matrix)
		{
			for (int column = 0; column < 4; ++column)
			{
				for (int row = 0; row < 4; ++row)
				{
					if (!std::isfinite(matrix[column][row]))
						return false;
				}
			}
			return true;
		}

		// The box's bounding sphere: its centre, and the farthest of its corners from it (half the longest of x + y + z,
		// x + y - z, x - y + z and -x + y + z over its axes, in double).
		static void GetDecalSphere(const glm::mat4& world, glm::vec3& centre, float& radius)
		{
			centre = glm::vec3(world[3]);
			const glm::dvec3 x(world[0]);
			const glm::dvec3 y(world[1]);
			const glm::dvec3 z(world[2]);
			double farthest = 0.0;
			for (const glm::dvec3& diagonal : { x + y + z, x + y - z, x - y + z, -x + y + z })
				farthest = std::max(farthest, glm::dot(diagonal, diagonal));
			radius = static_cast<float>(0.5 * std::sqrt(farthest));
		}

		struct RankedDecal
		{
			float Importance = 0.0f;
			float Rank = 0.0f; // the importance, times DecalHysteresis for a decal the previous render kept
			DecalKey Key{};
			uint32_t Index = 0;
		};

		static bool IsMoreImportant(float left, float right, const RankedDecal& first, const RankedDecal& second)
		{
			if (left != right)
				return left > right;
			if (first.Key != second.Key)
				return first.Key < second.Key;
			return first.Index < second.Index;
		}

	}

	DecalSelection SelectDecals(std::span<const DecalItem> decals, const CameraData& camera, uint32_t cap, std::span<const DecalKey> previousKept)
	{
		DecalSelection selection;
		std::vector<Utils::RankedDecal> ranked;
		ranked.reserve(decals.size());
		for (uint32_t index = 0; index < decals.size(); ++index)
		{
			const DecalItem& decal = decals[index];
			if ((decal.LayerMask & camera.LayerMask) == 0 || !(decal.Opacity > 0.0f) || !Utils::IsFiniteMatrix(decal.World)
				|| !Utils::IsFiniteMatrix(glm::inverse(decal.World)) || IsOutsideView(Utils::UnitDecalBox, decal.World, camera))
			{
				++selection.Culled;
				continue;
			}
			glm::vec3 centre(0.0f);
			float radius = 0.0f;
			Utils::GetDecalSphere(decal.World, centre, radius);
			const float distance = std::max(glm::length(centre - camera.Position) - radius, 1.0f);
			const float importance = radius / distance;
			ranked.push_back({ .Importance = importance, .Rank = importance, .Key = { .Entity = decal.Entity, .Serial = decal.Serial }, .Index = index });
		}

		// Past the cap, last render's kept decals rank with the hysteresis.
		if (ranked.size() > cap)
		{
			for (Utils::RankedDecal& decal : ranked)
			{
				if (std::ranges::binary_search(previousKept, decal.Key))
					decal.Rank = decal.Importance * DecalHysteresis;
			}
			std::ranges::sort(ranked, [](const Utils::RankedDecal& left, const Utils::RankedDecal& right)
			{
				return Utils::IsMoreImportant(left.Rank, right.Rank, left, right);
			});
			selection.Dropped = static_cast<uint32_t>(ranked.size() - cap);
			ranked.resize(cap);
		}

		// The materials' places, by plain importance.
		std::ranges::sort(ranked, [](const Utils::RankedDecal& left, const Utils::RankedDecal& right)
		{
			return Utils::IsMoreImportant(left.Importance, right.Importance, left, right);
		});
		std::vector<std::pair<uint32_t, uint32_t>> kept; // (decal index, material slot)
		kept.reserve(ranked.size());
		for (const Utils::RankedDecal& decal : ranked)
		{
			const AssetHandle material = decals[decal.Index].Material;
			const auto found = std::ranges::find(selection.Materials, material);
			if (found != selection.Materials.end())
			{
				kept.emplace_back(decal.Index, static_cast<uint32_t>(found - selection.Materials.begin()));
				continue;
			}
			if (selection.Materials.size() >= MaxDecalMaterials)
			{
				++selection.MaterialDropped;
				continue;
			}
			selection.Materials.push_back(material);
			kept.emplace_back(decal.Index, static_cast<uint32_t>(selection.Materials.size() - 1));
		}

		// The blend order.
		std::ranges::sort(kept, [decals](const std::pair<uint32_t, uint32_t>& left, const std::pair<uint32_t, uint32_t>& right)
		{
			const DecalItem& first = decals[left.first];
			const DecalItem& second = decals[right.first];
			if (first.SortOrder != second.SortOrder)
				return first.SortOrder < second.SortOrder;
			if (first.Entity != second.Entity)
				return first.Entity < second.Entity;
			if (first.Serial != second.Serial)
				return first.Serial < second.Serial;
			return left.first < right.first;
		});
		selection.Kept.reserve(kept.size());
		selection.MaterialSlots.reserve(kept.size());
		selection.KeptKeys.reserve(kept.size());
		for (const auto& [index, slot] : kept)
		{
			selection.Kept.push_back(index);
			selection.MaterialSlots.push_back(slot);
			selection.KeptKeys.push_back({ .Entity = decals[index].Entity, .Serial = decals[index].Serial });
		}
		std::ranges::sort(selection.KeptKeys);
		return selection;
	}

	DecalRecord MakeDecalRecord(const DecalItem& decal, uint32_t layer, const DecalMaterialFactors& factors)
	{
		constexpr double DegreesToRadians = std::numbers::pi / 180.0;
		DecalRecord record;
		record.WorldToBox = glm::inverse(decal.World);
		const glm::dvec3 axis(decal.World[1]);
		const double length = std::sqrt(glm::dot(axis, axis));
		record.Axis = length > 0.0 ? glm::vec3(axis / length) : glm::vec3(0.0f, 1.0f, 0.0f);
		record.Opacity = decal.Opacity;
		record.Fades = glm::vec4(static_cast<float>(DetMath::Cos(static_cast<double>(decal.AngleFadeStart) * DegreesToRadians)),
			static_cast<float>(DetMath::Cos(static_cast<double>(decal.AngleFadeEnd) * DegreesToRadians)), decal.FadeDistanceStart, decal.FadeDistanceEnd);
		record.EmissiveFactor = factors.EmissiveFactor;
		record.Layer = layer;
		record.Affect = factors.HasNormalMap ? decal.Affect : decal.Affect & ~DecalAffectNormalBit;
		record.NormalScale = factors.NormalScale;
		record.AlphaCutoff = factors.AlphaCutoff;
		return record;
	}

	DecalBounds MakeDecalBounds(const DecalItem& decal, const glm::mat4& view)
	{
		const glm::mat4 boxToView = view * decal.World;
		glm::vec3 centre(0.0f);
		float radius = 0.0f;
		Utils::GetDecalSphere(boxToView, centre, radius);
		glm::vec3 minimum(Aabb::EmptyBound);
		glm::vec3 maximum(-Aabb::EmptyBound);
		for (uint32_t corner = 0; corner < 8; ++corner)
		{
			const glm::vec4 local((corner & 1U) != 0 ? 0.5f : -0.5f, (corner & 2U) != 0 ? 0.5f : -0.5f, (corner & 4U) != 0 ? 0.5f : -0.5f, 1.0f);
			const glm::vec3 point(boxToView * local);
			minimum = glm::min(minimum, point);
			maximum = glm::max(maximum, point);
		}
		return DecalBounds{ .Sphere = glm::vec4(centre, radius), .BoxMin = glm::vec4(minimum, 0.0f), .BoxMax = glm::vec4(maximum, 0.0f) };
	}

	DecalConstants MakeDecalConstants(const LightClusterGrid& grid, uint32_t kept, uint32_t layers)
	{
		DecalConstants constants;
		constants.Grid = glm::uvec4(grid.TilesX, grid.TilesY, grid.Slices, kept == 0 ? 0U : (kept + 31U) / 32U);
		constants.Slicing = glm::vec4(grid.Near, grid.Far, grid.SliceScale, grid.SliceBias);
		constants.Counts = glm::uvec4(kept, layers, 0U, 0U);
		return constants;
	}

}
