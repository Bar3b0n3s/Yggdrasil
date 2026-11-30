#include "EnginePCH.h"
#include "Engine/AssetPipeline/Importers/FoliageImporter.h"

#include "Engine/Asset/FoliageData.h"
#include "Engine/AssetPipeline/Private/ImportErrors.h"

#include <array>
#include <format>
#include <string>
#include <utility>

// The foliage importer (FoliageImporter.h; Docs/Decisions/0068-m49-scatter.md decision 3A).

namespace Engine {

	namespace Utils {

		constexpr std::array<std::string_view, 1> FoliageExtensions = { ".foliage" };

	}

	std::span<const std::string_view> FoliageImporter::GetExtensions() const
	{
		return Utils::FoliageExtensions;
	}

	Result<ImportResult> FoliageImporter::Import(ImportContext& context, const AssetMetadata& metadata) const
	{
		const std::string sourcePath = context.GetSourcePath().ToString();
		Result<FoliageData> foliage = ReadFoliageSource(context.GetSourceBytes());
		if (!foliage.has_value())
			return std::unexpected(Utils::MakeImportFailed(foliage.error(), sourcePath, std::format("while importing foliage '{}'", sourcePath)));

		ImportResult result;
		result.Artifacts.push_back(
			ImportedArtifact{ .Handle = metadata.Handle, .Type = AssetType::Foliage, .SubAssetKey = {}, .Cooked = CookFoliage(*foliage, Version) });
		// The instances reference no asset, set explicitly as every importer's dependencies are.
		result.Dependencies = {};
		return result;
	}

}
