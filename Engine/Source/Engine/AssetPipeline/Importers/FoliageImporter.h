#pragma once

#include "Engine/AssetPipeline/IAssetImporter.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace Engine {

	// .foliage files (M49, Docs/Decisions/0068-m49-scatter.md decision 3A; Architecture §6.14, §7.4): ReadFoliageSource
	// (Asset/FoliageData.h), cooked unchanged with CookFoliage. One artifact, the instances, under the source's handle; no
	// sub-assets, no settings and no dependencies (the instances reference no asset: the Foliage component names the layers'
	// meshes and materials). A pure function of the source bytes and the importer version. Registered by RegisterBuiltinImporters,
	// with its row in Asset/SourceFormats.cpp (the importer Foliage, ".foliage", main type Foliage, importable), and made by
	// asset.create {type: "Foliage"} (an empty set) and foliage.edit. Thread-safe.
	class FoliageImporter final : public IAssetImporter
	{
	public:
		static constexpr std::string_view Id = "Foliage";
		static constexpr uint32_t Version = 1;

		[[nodiscard]] std::string_view GetId() const override { return Id; }
		[[nodiscard]] uint32_t GetVersion() const override { return Version; }
		[[nodiscard]] AssetType GetMainType() const override { return AssetType::Foliage; }
		// ".foliage".
		[[nodiscard]] std::span<const std::string_view> GetExtensions() const override;
		[[nodiscard]] std::string_view GetSettingsTypeName() const override { return {}; }

		// Errors: ImportFailed (Utils::MakeImportFailed) keeping the message of ReadFoliageSource's Parse, Validation or
		// UnsupportedVersion; atomic on failure.
		[[nodiscard]] Result<ImportResult> Import(ImportContext& context, const AssetMetadata& metadata) const override;
	};

}
