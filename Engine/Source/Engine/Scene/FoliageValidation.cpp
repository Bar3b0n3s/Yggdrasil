#include "EnginePCH.h"
#include "Engine/Scene/FoliageValidation.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

// The foliage checks of a scene (FoliageValidation.h; Docs/Decisions/0068-m49-scatter.md decision 3I).

namespace Engine {

	namespace Utils {

		// The asset `handle` loaded as `T`, or null when it is not one or does not load.
		template<typename T>
		[[nodiscard]] static AssetRef<T> LoadForFoliageCheck(AssetManager& assets, AssetHandle handle)
		{
			if (!handle.IsValid() || assets.GetAssetType(handle) != T::StaticType)
				return {};
			const Result<AssetRef<Asset>> loaded = assets.Load(handle);
			if (!loaded.has_value() || *loaded == nullptr)
				return {};
			return AssetCast<T>(*loaded);
		}

		// The findings joined with "; ".
		[[nodiscard]] static std::string JoinFoliageFindings(const std::vector<std::string>& findings)
		{
			std::string text;
			for (const std::string& finding : findings)
				text += text.empty() ? finding : "; " + finding;
			return text;
		}

		// Whether `instance` stands off the terrain: outside its extent, or off its surface less `sink` by more than the
		// tolerance.
		[[nodiscard]] static bool IsOffTerrain(const FoliageInstance& instance, const HeightfieldData& heightfield, const TerrainExtent& extent, float sink)
		{
			const std::optional<float> height = SampleTerrainHeight(heightfield, extent, glm::vec2(instance.Position.x, instance.Position.z));
			if (!height.has_value())
				return true;
			const double expected = static_cast<double>(*height) - static_cast<double>(sink);
			return std::abs(static_cast<double>(instance.Position.y) - expected) > static_cast<double>(FoliageSurfaceTolerance);
		}

		static void FindEntityFoliageIssues(const Scene& scene, ConstEntity entity, const FoliageComponent& foliage, AssetManager& assets,
			std::vector<FoliageSceneIssue>& issues)
		{
			const AssetRef<FoliageData> data = LoadForFoliageCheck<FoliageData>(assets, foliage.Instances.GetHandle());
			if (data == nullptr)
				return;
			const std::string path = scene.GetEntityPath(entity);
			// One finding of each code an entity (the validator keeps one diagnostic a site), naming every layer concerned.
			std::vector<std::string> invalid;
			for (size_t layer = 0; layer < data->Layers.size(); ++layer)
			{
				const size_t count = data->Layers[layer].size();
				if (count == 0)
					continue;
				if (layer >= foliage.Layers.size())
					invalid.push_back(std::format("layer {} ({} instance(s)) is past its {} layer(s)", layer, count, foliage.Layers.size()));
				else if (!foliage.Layers[layer].Mesh.GetHandle().IsValid())
					invalid.push_back(std::format("layer {} ({} instance(s)) has no Mesh", layer, count));
			}
			if (!invalid.empty())
			{
				issues.push_back(FoliageSceneIssue{ .Code = std::string(FoliageInvalidCode),
					.Severity = DiagnosticSeverity::Warning,
					.Entity = entity.GetUUID(),
					.Component = "Foliage",
					.Field = "Layers",
					.Message = std::format("the instances of the Foliage of '{}' hold layers it cannot draw, whose instances draw and collide nothing: {}", path,
						JoinFoliageFindings(invalid)),
					.Hint = "define each layer the instances hold and give it a Mesh, or clear its instances (foliage.edit {tool: \"Clear\", layer})" });
			}
			const TerrainComponent* terrain = entity.TryGetComponent<TerrainComponent>();
			if (terrain == nullptr)
				return;
			const AssetRef<HeightfieldData> heightfield = LoadForFoliageCheck<HeightfieldData>(assets, terrain->Heightfield.GetHandle());
			if (heightfield == nullptr)
				return;
			const TerrainExtent extent{ .Size = terrain->Size, .HeightScale = terrain->HeightScale };
			std::vector<std::string> off;
			uint32_t firstLayer = 0;
			const size_t layers = std::min(data->Layers.size(), foliage.Layers.size());
			for (size_t layer = 0; layer < layers; ++layer)
			{
				const float sink = foliage.Layers[layer].SinkDepth;
				size_t count = 0;
				for (const FoliageInstance& instance : data->Layers[layer])
					count += IsOffTerrain(instance, *heightfield, extent, sink) ? 1 : 0;
				if (count == 0)
					continue;
				if (off.empty())
					firstLayer = static_cast<uint32_t>(layer);
				off.push_back(std::format("{} of the {} instance(s) of layer {}", count, data->Layers[layer].size(), layer));
			}
			if (off.empty())
				return;
			issues.push_back(FoliageSceneIssue{ .Code = std::string(FoliageOffTerrainCode),
				.Severity = DiagnosticSeverity::Warning,
				.Entity = entity.GetUUID(),
				.Component = "Foliage",
				.Field = "Instances",
				.Message = std::format("instances of the Foliage of '{}' stand off the terrain (outside it, or more than {} m off its surface less their layer's "
									   "SinkDepth), floating or sunk where a resculpt left them: {}",
					path, FoliageSurfaceTolerance, JoinFoliageFindings(off)),
				.Hint = std::format("snap them back onto the surface with foliage.edit {{entity, tool: \"Snap\", layer: {}}}, one call a layer", firstLayer) });
		}

	}

	std::vector<FoliageSceneIssue> FindFoliageIssues(const Scene& scene, AssetManager& assets)
	{
		std::vector<FoliageSceneIssue> issues;
		if (scene.GetRegistry().view<FoliageComponent>().empty())
			return issues;
		scene.ForEachCanonical([&scene, &assets, &issues](ConstEntity entity)
		{
			if (entity.HasComponent<HierarchyDisabledTag>())
				return;
			if (const FoliageComponent* foliage = entity.TryGetComponent<FoliageComponent>())
				Utils::FindEntityFoliageIssues(scene, entity, *foliage, assets, issues);
		});
		return issues;
	}

}
