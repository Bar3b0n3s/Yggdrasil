#include "EditorPCH.h"
#include "EditorCore/Terrain/TerrainEditing.h"

#include "EditorCore/Commands/AssetEditCommand.h"
#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Private/EditorFileError.h"
#include "Engine/Asset/AssetMetadata.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/AssetPipeline/Importers/TextureImporter.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Terrain sculpting, holes and painting (TerrainEditing.h; Docs/Decisions/0037-m26-contract.md decision 23; M54's holes and
// second splat map, Docs/Decisions/0074-m54-terrain-for-islands.md decisions 3C and 3G), stream T-E. The brushes compute in
// double precision with IEEE-exact operations (+, -, *, /, floor) in one fixed order, and round every result half to even
// without reading the floating-point environment, so a stroke gives the same bytes in every configuration. EditTerrain writes
// through one EditorTransaction: the sources' AssetEditCommand, their synchronous reimports and, when a paint made a splat
// map, the SceneEdit that assigns it; a failure before the commit rolls all of it back.

namespace Engine {

	namespace Utils {

		// The stroke's limits (TerrainStroke's comments; terrain.edit's registry ranges).
		constexpr size_t MaxTerrainStrokePoints = 4096;
		constexpr float MaxTerrainBrushRadius = 1000.0f;
		// The sum of a splat texel's four weights.
		constexpr uint32_t SplatWeightSum = 255;
		// The bytes of one RGBA8 splat texel.
		constexpr size_t SplatTexelBytes = 4;
		// The layers one splat map weighs (M54: layers 4 to 7 paint the second map, decision 3G).
		constexpr uint32_t SplatMapLayers = 4;
		static_assert(MaxTerrainLayers == 2 * SplatMapLayers, "two splat maps weigh a terrain's layers");
		// The most `-<n>` suffixes the first paint tries for a free splat-map name.
		constexpr uint32_t MaxSplatNameSuffix = 10000;

		// `value` rounded to the nearest integer, ties to even, whatever the rounding mode (finite values only).
		[[nodiscard]] static double RoundHalfToEven(double value)
		{
			const double floored = std::floor(value);
			const double fraction = value - floored;
			if (fraction > 0.5)
				return floored + 1.0;
			if (fraction < 0.5)
				return floored;
			return std::fmod(floored, 2.0) == 0.0 ? floored : floored + 1.0;
		}

		// `value` rounded half to even and clamped to [0, maximum].
		[[nodiscard]] static uint32_t RoundAndClamp(double value, uint32_t maximum)
		{
			return static_cast<uint32_t>(std::clamp(RoundHalfToEven(value), 0.0, static_cast<double>(maximum)));
		}

		// The brush's falloff at the squared distance `distanceSquared` from a dab of squared radius `radiusSquared`:
		// (1 - (d / r)^2)^2 inside the brush, 0 at and beyond its edge.
		[[nodiscard]] static double GetBrushWeight(double distanceSquared, double radiusSquared)
		{
			if (!(distanceSquared < radiusSquared))
				return 0.0;
			const double inside = 1.0 - distanceSquared / radiusSquared;
			return inside * inside;
		}

		// The inclusive range of grid indices [first, last] whose coordinate index * spacing + offset may lie within `radius`
		// of `centre` (one index of margin each side, so rounding never drops a point the weight would reach), clamped to
		// [0, count - 1]; nullopt when the range is empty.
		[[nodiscard]] static std::optional<std::pair<uint32_t, uint32_t>> GetBrushIndexRange(double centre, double radius, double spacing, double offset,
			uint32_t count)
		{
			const double first = std::floor((centre - radius - offset) / spacing) - 1.0;
			const double last = std::floor((centre + radius - offset) / spacing) + 1.0;
			const double maximum = static_cast<double>(count - 1);
			if (!(last >= 0.0) || !(first <= maximum))
				return std::nullopt;
			return std::pair{ static_cast<uint32_t>(std::max(first, 0.0)), static_cast<uint32_t>(std::min(last, maximum)) };
		}

		// The value of `tool` for one sample: `current` moved by the dab's `amount` (Strength times the falloff) in samples.
		[[nodiscard]] static double SculptSample(TerrainTool tool, double current, double amount, double samplesPerMetre, double target)
		{
			switch (tool)
			{
				case TerrainTool::Raise:   return current + amount * samplesPerMetre;
				case TerrainTool::Lower:   return current - amount * samplesPerMetre;
				case TerrainTool::Flatten:
				case TerrainTool::Smooth:  return current + amount * (target - current);
				case TerrainTool::Paint:
				case TerrainTool::Hole:
				case TerrainTool::Fill:    break;
			}
			ENGINE_CORE_ASSERT(false, "Paint, Hole and Fill change no height");
			return current;
		}

		// Moves the weight `weights[layer]` towards SplatWeightSum by `amount` of its distance and rescales the others so all
		// of `weights` sum to SplatWeightSum (largest remainders, ties to the lowest layer); with the others all zero the layer
		// takes the whole sum. `weights` holds one texel's four weights (one splat map) or, M54, its eight (both maps): layers
		// that weigh 0 stay 0 (a unit of the deficit goes only to a layer with a remainder), so the four-weight result of a
		// texel is its eight-weight result over a second map of zeros.
		static void PaintWeights(std::span<uint32_t> weights, uint32_t layer, double amount)
		{
			const uint32_t current = weights[layer];
			uint32_t others = 0;
			for (uint32_t channel = 0; channel < weights.size(); ++channel)
			{
				if (channel != layer)
					others += weights[channel];
			}
			if (others == 0)
			{
				weights[layer] = SplatWeightSum;
				return;
			}
			const uint32_t painted = RoundAndClamp(static_cast<double>(current) + amount * static_cast<double>(SplatWeightSum - current), SplatWeightSum);
			const uint32_t rest = SplatWeightSum - painted;
			std::array<uint32_t, MaxTerrainLayers> remainders{};
			uint32_t assigned = 0;
			for (uint32_t channel = 0; channel < weights.size(); ++channel)
			{
				if (channel == layer)
					continue;
				const uint32_t scaled = weights[channel] * rest;
				weights[channel] = scaled / others;
				remainders[channel] = scaled % others;
				assigned += weights[channel];
			}
			weights[layer] = painted;
			// Fewer units than the other layers remain: one each to the layers of the largest remainders.
			const auto count = static_cast<uint32_t>(weights.size());
			for (uint32_t deficit = rest - assigned; deficit > 0; --deficit)
			{
				uint32_t best = count;
				for (uint32_t channel = 0; channel < count; ++channel)
				{
					if (channel != layer && (best == count || remainders[channel] > remainders[best]))
						best = channel;
				}
				weights[best] += 1;
				remainders[best] = 0;
			}
		}

		// Checks `stroke` for a terrain of `extent`: InvalidArgument located at the terrain.edit param the member is (the
		// stroke's members are that method's params, so its handler passes the location on).
		[[nodiscard]] static Status ValidateTerrainStroke(const TerrainStroke& stroke, const TerrainExtent& extent)
		{
			const auto refuse = [](std::string_view pointer, std::string message)
			{
				ErrorLocation location;
				location.JsonPointer = std::string(pointer);
				return std::unexpected(Error(ErrorCode::InvalidArgument, std::move(message)).WithLocation(std::move(location)));
			};
			if (stroke.Points.empty() || stroke.Points.size() > MaxTerrainStrokePoints)
				return refuse("/points", std::format("a terrain stroke holds 1 to {} points, not {}", MaxTerrainStrokePoints, stroke.Points.size()));
			for (size_t index = 0; index < stroke.Points.size(); ++index)
			{
				if (!std::isfinite(stroke.Points[index].x) || !std::isfinite(stroke.Points[index].y))
					return refuse(std::format("/points/{}", index), std::format("point {} of the stroke is not finite", index));
			}
			if (!(stroke.Radius > 0.0f && stroke.Radius <= MaxTerrainBrushRadius))
				return refuse("/radius", std::format("the brush's radius is {} m; it must be above 0 and at most {} m", stroke.Radius, MaxTerrainBrushRadius));
			if (!(stroke.Strength >= 0.0f && stroke.Strength <= 1.0f))
				return refuse("/strength", std::format("the stroke's strength is {}; it must be from 0 to 1", stroke.Strength));
			if (stroke.Tool == TerrainTool::Flatten && !(stroke.Height >= 0.0f && stroke.Height <= extent.HeightScale))
			{
				return refuse("/height",
					std::format("Flatten's height is {} m; it must be from 0 to the terrain's HeightScale, {} m", stroke.Height, extent.HeightScale));
			}
			if (stroke.Tool == TerrainTool::Paint && stroke.Layer >= MaxTerrainLayers)
				return refuse("/layer", std::format("Paint's layer is {}; a terrain has layers 0 to {}", stroke.Layer, MaxTerrainLayers - 1));
			return {};
		}

		// The project source of a main asset of the importer `importer`, or of type `type`: NotFound for a handle the registry
		// does not hold; InvalidArgument for a built-in, a sub-asset or a dependency, or an asset of another type.
		[[nodiscard]] static Result<const AssetRecord*> FindTerrainSource(const EditorAssetManager& assets, AssetHandle handle, AssetType type,
			std::string_view field, std::string_view entityPath)
		{
			if (IsBuiltinAssetHandle(handle) || assets.GetBuiltins().Find(handle) != nullptr)
			{
				return MakeError(ErrorCode::InvalidArgument, "the {} of the Terrain of '{}' is the built-in '{}', which terrain.edit cannot change", field, entityPath,
					assets.GetReferencePath(handle));
			}
			const AssetRecord* record = assets.GetRegistry().Find(handle);
			if (record == nullptr)
			{
				return std::unexpected(Error(ErrorCode::NotFound, std::format("the {} {} of the Terrain of '{}' is not an asset of the project", field, handle.ToString(), entityPath))
						.WithHint("assign one of the project's assets to the field"));
			}
			if (record->Metadata.Kind != AssetMetaKind::Asset || record->Metadata.Handle != handle || record->Metadata.Type != type)
			{
				return MakeError(ErrorCode::InvalidArgument, "the {} of the Terrain of '{}' is '{}', not a {} source", field, entityPath, assets.GetReferencePath(handle),
					AssetTypeToString(type));
			}
			return record;
		}

		// Whether the import settings `settings` of a Texture make a data texture (Usage Linear and Compression None): merging
		// those two members changes nothing. A .meta written before TextureImporter version 2 lacks Compression, which reads
		// as Auto, so it is not one.
		[[nodiscard]] static bool IsDataTexture(const EditorAssetManager& assets, const AssetMetadata& metadata)
		{
			if (metadata.Importer != TextureImporter::Id)
				return false;
			const Result<VariantValue> merged = assets.MergeImportSettings(TextureImporter::Id, metadata.Settings, Json{ { "Usage", "Linear" }, { "Compression", "None" } });
			return merged.has_value() && *merged == metadata.Settings;
		}

		// The first free splat-map path of `entity`'s first paint (TerrainEditing.h): `<stem>.<entity id>.<kind>.png` beside the
		// heightfield `heightfield`, else `<stem>.<entity id>-<n>.<kind>.png` from n = 2, `kind` "splat" for the first map and
		// (M54) "splat2" for the second; free means neither the file nor its .meta exists. Errors: AlreadyExists when
		// MaxSplatNameSuffix names are taken; the path rules' (Validation).
		[[nodiscard]] static Result<VfsPath> FindFreeSplatMapPath(const VirtualFileSystem& vfs, const VfsPath& heightfield, UUID entity, std::string_view kind)
		{
			const VfsPath folder = heightfield.GetParent();
			const std::string stem = std::format("{}.{}", heightfield.GetStem(), entity.ToString());
			for (uint32_t suffix = 1; suffix <= MaxSplatNameSuffix; ++suffix)
			{
				const std::string name = suffix == 1 ? std::format("{}.{}.png", stem, kind) : std::format("{}-{}.{}.png", stem, suffix, kind);
				ENGINE_TRY_ASSIGN(const VfsPath path, folder.Join(name));
				ENGINE_TRY_ASSIGN(const VfsPath meta, GetMetaPath(path));
				if (!vfs.Exists(path) && !vfs.Exists(meta))
					return path;
			}
			return MakeError(ErrorCode::AlreadyExists, "every splat-map name of the Terrain {} beside '{}' is taken", entity.ToString(), heightfield.GetPath());
		}

		// The project-relative text of a project:// path.
		[[nodiscard]] static std::string ToRelative(const VfsPath& path)
		{
			return std::string(path.GetPath());
		}

		// An asset a stroke rewrote, to reimport: its handle and its source, project-relative.
		struct TerrainReimport
		{
			AssetHandle Handle{};
			std::string Path{};
		};

		// What a stroke writes: the files of its one AssetEditCommand, the assets to reimport (the heightfield, or each splat
		// map the stroke rewrote or made, the first map first) and, for a first paint, the splat maps to assign.
		struct TerrainWrite
		{
			std::vector<AssetFileEdit> Edits{};
			std::vector<TerrainReimport> Reimported{};
			std::optional<AssetHandle> AssignedSplatMap{};
			std::optional<AssetHandle> AssignedSplatMap2{}; // M54
			TerrainEditResult Result{};
		};

		// The heightfield source of `terrain` read and checked (sculpting, and naming and sizing a first paint's splat map).
		struct TerrainHeightfieldSource
		{
			AssetHandle Handle{};
			VfsPath Path{};
			Buffer Bytes{};
			HeightfieldData Data{};
		};

		[[nodiscard]] static Result<TerrainHeightfieldSource> ReadTerrainHeightfield(EditorContext& editor, const TerrainComponent& terrain,
			std::string_view entityPath)
		{
			const AssetHandle handle = terrain.Heightfield.GetHandle();
			if (!handle.IsValid())
			{
				return std::unexpected(Error(ErrorCode::NotFound, std::format("the Terrain of '{}' has no Heightfield", entityPath))
						.WithHint("assign one: asset.create {type: \"Heightfield\"} makes a flat heightfield, terrain.importHeightmap converts a heightmap"));
			}
			ENGINE_TRY_ASSIGN(const AssetRecord* record, FindTerrainSource(editor.GetAssets(), handle, AssetType::Heightfield, "Heightfield", entityPath));
			TerrainHeightfieldSource source{ .Handle = handle, .Path = record->SourcePath };
			Result<Buffer> bytes = editor.GetVfs().ReadFile(source.Path);
			if (!bytes.has_value())
			{
				if (bytes.error().GetCode() == ErrorCode::NotFound)
					return MakeError(ErrorCode::NotFound, "the Heightfield source '{}' of the Terrain of '{}' does not exist", source.Path.GetPath(), entityPath);
				return std::unexpected(ToEditorFileError(std::move(bytes).error()));
			}
			source.Bytes = std::move(*bytes);
			Result<HeightfieldData> data = ReadHeightfieldSource(source.Bytes);
			if (!data.has_value())
			{
				return std::unexpected(Error(ErrorCode::ImportFailed, std::format("'{}' cannot be read as a heightfield: {}", source.Path.GetPath(), data.error().GetMessageText()))
						.WithHint("project.validate reports what is wrong with the file; reimport or recreate it, then edit again"));
			}
			source.Data = std::move(*data);
			return source;
		}

		// A sculpting stroke's write: the heightfield's new source when a sample changed.
		[[nodiscard]] static Result<TerrainWrite> PlanSculpt(EditorContext& editor, const TerrainComponent& terrain, const TerrainExtent& extent,
			const TerrainStroke& stroke, std::string_view entityPath)
		{
			ENGINE_TRY_ASSIGN(TerrainHeightfieldSource source, ReadTerrainHeightfield(editor, terrain, entityPath));
			HeightfieldData sculpted = source.Data;
			ApplyTerrainSculpt(sculpted, extent, stroke);
			TerrainWrite write;
			write.Result.Path = ToRelative(source.Path);
			for (size_t index = 0; index < sculpted.Heights.size(); ++index)
			{
				const bool hole = !sculpted.Holes.empty() && sculpted.Holes[index] != 0;
				const bool wasHole = !source.Data.Holes.empty() && source.Data.Holes[index] != 0;
				write.Result.Changed += sculpted.Heights[index] != source.Data.Heights[index] || hole != wasHole ? 1U : 0U;
			}
			if (write.Result.Changed == 0)
				return write;
			write.Edits.push_back(
				AssetFileEdit{ .Path = source.Path, .Kind = AssetFileKind::File, .Before = std::move(source.Bytes), .After = WriteHeightfieldSource(sculpted) });
			write.Reimported.push_back(TerrainReimport{ .Handle = source.Handle, .Path = write.Result.Path });
			return write;
		}

		// A splat map a paint reads or makes: its asset, its source, its bytes before the paint (none for a map the paint
		// makes), its new .meta (a map the paint makes) and its texels.
		struct SplatMapSource
		{
			AssetHandle Handle{};
			VfsPath Path{};
			std::optional<Buffer> Before{};
			std::optional<AssetMetadata> Created{};
			TerrainSplatImage Image{};
		};

		// The splat map `handle`, the Terrain's field `field` (SplatMap or, M54, SplatMap2), read for painting. Errors:
		// FindTerrainSource's; InvalidArgument for a map not imported as a data texture (TERRAIN_SPLAT_NOT_RAW's case) or not a
		// .png; NotFound for a missing source; ImportFailed for a source that is not a PNG; the read's.
		[[nodiscard]] static Result<SplatMapSource> ReadSplatMap(EditorContext& editor, AssetHandle handle, std::string_view field, std::string_view entityPath)
		{
			EditorAssetManager& assets = editor.GetAssets();
			ENGINE_TRY_ASSIGN(const AssetRecord* record, FindTerrainSource(assets, handle, AssetType::Texture, field, entityPath));
			if (!IsDataTexture(assets, record->Metadata))
			{
				return std::unexpected(Error(ErrorCode::InvalidArgument,
					std::format("the {} '{}' of the Terrain of '{}' is not imported as a data texture (Usage Linear, Compression None), so terrain.edit "
								"cannot paint it (TERRAIN_SPLAT_NOT_RAW)",
						field, record->SourcePath.GetPath(), entityPath))
						.WithHint("set its import settings with asset.setImportSettings {settings: {Usage: \"Linear\", Compression: \"None\"}}"));
			}
			if (record->SourcePath.GetExtension() != ".png")
			{
				return std::unexpected(Error(ErrorCode::InvalidArgument,
					std::format("the {} '{}' of the Terrain of '{}' is not a .png, the splat maps terrain.edit paints", field, record->SourcePath.GetPath(), entityPath))
						.WithHint(std::format("clear the Terrain's {}{}, and the first paint makes a .png splat map", field,
							field == "SplatMap" ? " (and its SplatMap2, which weighs nothing without it: a paint refuses that pair)" : "")));
			}
			SplatMapSource source{ .Handle = handle, .Path = record->SourcePath };
			Result<Buffer> bytes = editor.GetVfs().ReadFile(source.Path);
			if (!bytes.has_value())
			{
				if (bytes.error().GetCode() == ErrorCode::NotFound)
					return MakeError(ErrorCode::NotFound, "the {} source '{}' of the Terrain of '{}' does not exist", field, source.Path.GetPath(), entityPath);
				return std::unexpected(ToEditorFileError(std::move(bytes).error()));
			}
			Result<Image> image = DecodePng(*bytes);
			if (!image.has_value())
			{
				return std::unexpected(Error(ErrorCode::ImportFailed, std::format("'{}' cannot be read as a PNG: {}", source.Path.GetPath(), image.error().GetMessageText()))
						.WithHint("project.validate reports what is wrong with the file; replace it, then paint again"));
			}
			source.Image.Width = image->Width;
			source.Image.Height = image->Height;
			source.Image.Texels.resize(image->Pixels.size());
			std::ranges::transform(image->Pixels, source.Image.Texels.begin(), [](std::byte value)
			{
				return static_cast<uint8_t>(value);
			});
			source.Before = std::move(*bytes);
			return source;
		}

		// A splat map `entity`'s first paint makes (TerrainEditing.h): the first free `kind` name beside the heightfield
		// `heightfield` (FindFreeSplatMapPath), `width` x `height` texels each `texel`, its .meta a data texture's.
		[[nodiscard]] static Result<SplatMapSource> MakeSplatMap(EditorContext& editor, const VfsPath& heightfield, UUID entity, std::string_view kind,
			uint32_t width, uint32_t height, std::array<uint8_t, SplatTexelBytes> texel)
		{
			EditorAssetManager& assets = editor.GetAssets();
			SplatMapSource source;
			ENGINE_TRY_ASSIGN(source.Path, FindFreeSplatMapPath(editor.GetVfs(), heightfield, entity, kind));
			ENGINE_TRY_ASSIGN(AssetMetadata metadata, assets.CreateMetadata(source.Path));
			ENGINE_TRY_ASSIGN(metadata.Settings,
				assets.MergeImportSettings(metadata.Importer, metadata.Settings, Json{ { "Usage", "Linear" }, { "Compression", "None" } }));
			source.Handle = metadata.Handle;
			source.Created = std::move(metadata);
			source.Image.Width = width;
			source.Image.Height = height;
			source.Image.Texels.reserve(static_cast<size_t>(width) * height * SplatTexelBytes);
			for (size_t index = 0; index < static_cast<size_t>(width) * height; ++index)
				source.Image.Texels.insert(source.Image.Texels.end(), texel.begin(), texel.end());
			return source;
		}

		// Adds `source`'s write to `write` when the paint changed it or made it: its PNG, its .meta when made (and the map to
		// assign, as the Terrain's second map when `second`), its reimport.
		[[nodiscard]] static Status AddSplatMapWrite(TerrainWrite& write, SplatMapSource& source, bool changed, bool second)
		{
			if (!changed && !source.Created.has_value())
				return {};
			ENGINE_TRY_ASSIGN(Image image, CreateImage(source.Image.Width, source.Image.Height, nvrhi::Format::RGBA8_UNORM));
			std::ranges::transform(source.Image.Texels, image.Pixels.begin(), [](uint8_t value)
			{
				return static_cast<std::byte>(value);
			});
			ENGINE_TRY_ASSIGN(Buffer png, EncodePng(image));
			write.Edits.push_back(AssetFileEdit{ .Path = source.Path, .Kind = AssetFileKind::File, .Before = std::move(source.Before), .After = std::move(png) });
			if (source.Created.has_value())
			{
				ENGINE_TRY_ASSIGN(const VfsPath metaPath, GetMetaPath(source.Path));
				const std::string metaText = SerializeAssetMetadata(*source.Created);
				const std::span<const std::byte> metaBytes = AsBytes(metaText);
				write.Edits.push_back(AssetFileEdit{ .Path = metaPath, .Kind = AssetFileKind::File, .Before = std::nullopt, .After = Buffer(metaBytes.begin(), metaBytes.end()) });
				(second ? write.AssignedSplatMap2 : write.AssignedSplatMap) = source.Handle;
			}
			write.Reimported.push_back(TerrainReimport{ .Handle = source.Handle, .Path = ToRelative(source.Path) });
			if (second)
				write.Result.SplatMap2 = ToRelative(source.Path);
			return {};
		}

		// A painting stroke's write: each splat map's new PNG when one of its texels changed, or, for a terrain without the
		// map a stroke paints, a new splat map with its .meta (a data texture), assigned in the same step (M54: the second
		// map at the first paint of a layer from 4, decision 3G).
		[[nodiscard]] static Result<TerrainWrite> PlanPaint(EditorContext& editor, ConstEntity entity, const TerrainComponent& terrain,
			const TerrainExtent& extent, const TerrainStroke& stroke, std::string_view entityPath)
		{
			// M54 (the W54.3 review's finding 4): a SplatMap2 weighs nothing without a SplatMap (TerrainComponent.h), so a paint
			// would make a first map of layer 0 beside the second's weights, every texel outside the stroke summing past 255.
			if (terrain.SplatMap2.GetHandle().IsValid() && !terrain.SplatMap.GetHandle().IsValid())
			{
				return std::unexpected(Error(ErrorCode::InvalidArgument,
					std::format("the Terrain of '{}' has a SplatMap2 and no SplatMap: the SplatMap2 weighs nothing without a SplatMap, and a paint would make "
								"a first map of layer 0 beside its weights",
						entityPath))
						.WithHint("assign the SplatMap it was painted with, or clear SplatMap2"));
			}
			// The heightfield's source names a map the paint makes (and sizes the first).
			std::optional<VfsPath> heightfieldPath;
			std::optional<uint32_t> heightfieldCells;
			if (!terrain.SplatMap.GetHandle().IsValid() || (!terrain.SplatMap2.GetHandle().IsValid() && stroke.Layer >= SplatMapLayers))
			{
				ENGINE_TRY_ASSIGN(const TerrainHeightfieldSource heightfield, ReadTerrainHeightfield(editor, terrain, entityPath));
				heightfieldPath = heightfield.Path;
				heightfieldCells = heightfield.Data.Resolution - 1;
			}
			SplatMapSource first;
			if (const AssetHandle handle = terrain.SplatMap.GetHandle(); handle.IsValid())
			{
				ENGINE_TRY_ASSIGN(first, ReadSplatMap(editor, handle, "SplatMap", entityPath));
			}
			else
			{
				// The first paint: a map of the heightfield's cells, layer 0 everywhere, named after the entity.
				ENGINE_TRY_ASSIGN(first, MakeSplatMap(editor, *heightfieldPath, entity.GetUUID(), "splat", *heightfieldCells, *heightfieldCells, { static_cast<uint8_t>(SplatWeightSum), 0, 0, 0 }));
			}
			// M54: the second map, read when the terrain has one, made at the first paint of a layer from 4 at the first map's
			// size with every weight 0, otherwise none (the stroke paints the first map as before M54).
			std::optional<SplatMapSource> second;
			if (const AssetHandle handle = terrain.SplatMap2.GetHandle(); handle.IsValid())
			{
				ENGINE_TRY_ASSIGN(second, ReadSplatMap(editor, handle, "SplatMap2", entityPath));
				if (second->Image.Width != first.Image.Width || second->Image.Height != first.Image.Height)
				{
					return std::unexpected(Error(ErrorCode::InvalidArgument,
						std::format("the SplatMap2 '{}' of the Terrain of '{}' is {} x {} texels and its SplatMap '{}' {} x {}; terrain.edit paints two maps of one size",
							second->Path.GetPath(), entityPath, second->Image.Width, second->Image.Height, first.Path.GetPath(), first.Image.Width, first.Image.Height))
							.WithHint("resize one map to the other's size, or clear SplatMap2 and paint a layer from 4 to make one of the first map's size"));
				}
			}
			else if (stroke.Layer >= SplatMapLayers)
			{
				ENGINE_TRY_ASSIGN(second, MakeSplatMap(editor, *heightfieldPath, entity.GetUUID(), "splat2", first.Image.Width, first.Image.Height, { 0, 0, 0, 0 }));
			}

			const TerrainSplatImage firstBefore = first.Image;
			TerrainSplatImage noSecond;
			TerrainSplatImage& secondImage = second.has_value() ? second->Image : noSecond;
			const TerrainSplatImage secondBefore = secondImage;
			ApplyTerrainPaint(first.Image, secondImage, extent, stroke);
			TerrainWrite write;
			write.Result.Path = ToRelative(first.Path);
			write.Result.CreatedSplatMap = first.Created.has_value();
			write.Result.CreatedSplatMap2 = second.has_value() && second->Created.has_value();
			bool firstChanged = false;
			bool secondChanged = false;
			const auto texelChanged = [](const TerrainSplatImage& image, const TerrainSplatImage& before, size_t texel)
			{
				return !image.Texels.empty()
					&& !std::equal(image.Texels.begin() + static_cast<ptrdiff_t>(texel), image.Texels.begin() + static_cast<ptrdiff_t>(texel + SplatTexelBytes),
						before.Texels.begin() + static_cast<ptrdiff_t>(texel));
			};
			for (size_t texel = 0; texel < first.Image.Texels.size(); texel += SplatTexelBytes)
			{
				const bool changedFirst = texelChanged(first.Image, firstBefore, texel);
				const bool changedSecond = texelChanged(secondImage, secondBefore, texel);
				firstChanged = firstChanged || changedFirst;
				secondChanged = secondChanged || changedSecond;
				write.Result.Changed += changedFirst || changedSecond ? 1U : 0U;
			}
			ENGINE_TRY(AddSplatMapWrite(write, first, firstChanged, false));
			if (second.has_value())
			{
				ENGINE_TRY(AddSplatMapWrite(write, *second, secondChanged, true));
			}
			return write;
		}

	}

	void ApplyTerrainSculpt(HeightfieldData& heightfield, const TerrainExtent& extent, const TerrainStroke& stroke)
	{
		ENGINE_CORE_ASSERT(stroke.Tool != TerrainTool::Paint, "ApplyTerrainSculpt is given a Paint stroke");
		ENGINE_CORE_ASSERT(ValidateHeightfieldData(heightfield).has_value(), "ApplyTerrainSculpt is given an invalid heightfield");
		ENGINE_CORE_ASSERT(extent.Size.x > 0.0f && extent.Size.y > 0.0f && extent.HeightScale > 0.0f, "ApplyTerrainSculpt is given an empty terrain");
		const uint32_t resolution = heightfield.Resolution;
		const double cells = static_cast<double>(resolution - 1);
		const double sizeX = static_cast<double>(extent.Size.x);
		const double sizeZ = static_cast<double>(extent.Size.y);
		const double spacingX = sizeX / cells;
		const double spacingZ = sizeZ / cells;
		const double radius = static_cast<double>(stroke.Radius);
		const double radiusSquared = radius * radius;
		const double strength = static_cast<double>(stroke.Strength);
		const double samplesPerMetre = static_cast<double>(MaxHeightfieldSample) / static_cast<double>(extent.HeightScale);
		const double flattenTarget = std::clamp(static_cast<double>(stroke.Height) * samplesPerMetre, 0.0, static_cast<double>(MaxHeightfieldSample));
		// Smooth's copy of the dab's samples and their neighbours as the previous dab left them, so a dab's own changes never
		// feed its means: the box [firstX, firstX + width) x [firstZ, ...) of the heightfield.
		std::vector<uint16_t> previous;
		uint32_t previousX = 0;
		uint32_t previousZ = 0;
		uint32_t previousWidth = 0;
		// M54: Hole and Fill mark and clear samples; a Hole stroke gives a heightfield without holes its Resolution^2 flags.
		const bool holes = stroke.Tool == TerrainTool::Hole || stroke.Tool == TerrainTool::Fill;
		if (stroke.Tool == TerrainTool::Hole && heightfield.Holes.empty())
			heightfield.Holes.assign(heightfield.Heights.size(), 0);
		const auto neighbour = [resolution](uint32_t index, int32_t offset) -> uint32_t
		{
			if (offset < 0)
				return index == 0 ? 0U : index - 1U;
			if (offset > 0)
				return index + 1U == resolution ? index : index + 1U;
			return index;
		};
		for (const glm::vec2 point : stroke.Points)
		{
			const double centreX = static_cast<double>(point.x);
			const double centreZ = static_cast<double>(point.y);
			const auto rangeX = Utils::GetBrushIndexRange(centreX, radius, spacingX, 0.0, resolution);
			const auto rangeZ = Utils::GetBrushIndexRange(centreZ, radius, spacingZ, 0.0, resolution);
			if (!rangeX.has_value() || !rangeZ.has_value())
				continue;
			if (stroke.Tool == TerrainTool::Smooth)
			{
				previousX = neighbour(rangeX->first, -1);
				previousZ = neighbour(rangeZ->first, -1);
				previousWidth = neighbour(rangeX->second, 1) - previousX + 1;
				const uint32_t previousDepth = neighbour(rangeZ->second, 1) - previousZ + 1;
				previous.resize(static_cast<size_t>(previousWidth) * previousDepth);
				for (uint32_t z = 0; z < previousDepth; ++z)
				{
					const auto row = heightfield.Heights.begin() + static_cast<ptrdiff_t>(previousX + static_cast<size_t>(resolution) * (previousZ + z));
					std::copy(row, row + previousWidth, previous.begin() + static_cast<ptrdiff_t>(static_cast<size_t>(previousWidth) * z));
				}
			}
			for (uint32_t z = rangeZ->first; z <= rangeZ->second; ++z)
			{
				const double distanceZ = static_cast<double>(z) * sizeZ / cells - centreZ;
				for (uint32_t x = rangeX->first; x <= rangeX->second; ++x)
				{
					const double distanceX = static_cast<double>(x) * sizeX / cells - centreX;
					const double weight = Utils::GetBrushWeight(distanceX * distanceX + distanceZ * distanceZ, radiusSquared);
					if (weight == 0.0)
						continue;
					if (holes)
					{
						if (!heightfield.Holes.empty())
							heightfield.Holes[x + static_cast<size_t>(resolution) * z] = stroke.Tool == TerrainTool::Hole ? uint8_t{ 1 } : uint8_t{ 0 };
						continue;
					}
					uint16_t& sample = heightfield.Heights[x + static_cast<size_t>(resolution) * z];
					double target = flattenTarget;
					if (stroke.Tool == TerrainTool::Smooth)
					{
						// The mean of the 3 x 3 neighbourhood, its indices clamped at the edges, summed row by row.
						double sum = 0.0;
						for (int32_t offsetZ = -1; offsetZ <= 1; ++offsetZ)
						{
							const uint32_t neighbourZ = neighbour(z, offsetZ) - previousZ;
							for (int32_t offsetX = -1; offsetX <= 1; ++offsetX)
							{
								const uint32_t neighbourX = neighbour(x, offsetX) - previousX;
								sum += static_cast<double>(previous[neighbourX + static_cast<size_t>(previousWidth) * neighbourZ]);
							}
						}
						target = sum / 9.0;
					}
					const double value = Utils::SculptSample(stroke.Tool, static_cast<double>(sample), strength * weight, samplesPerMetre, target);
					sample = static_cast<uint16_t>(Utils::RoundAndClamp(value, MaxHeightfieldSample));
				}
			}
		}
		// M54: no hole left, no flags (the source is written as version 1 again).
		if (holes && !HasHeightfieldHoles(heightfield))
			heightfield.Holes.clear();
	}

	void ApplyTerrainPaint(TerrainSplatImage& splat, TerrainSplatImage& splat2, const TerrainExtent& extent, const TerrainStroke& stroke)
	{
		ENGINE_CORE_ASSERT(stroke.Tool == TerrainTool::Paint, "ApplyTerrainPaint is given a sculpting stroke");
		ENGINE_CORE_ASSERT(splat.Width > 0 && splat.Height > 0 && splat.Texels.size() == static_cast<size_t>(splat.Width) * splat.Height * Utils::SplatTexelBytes,
			"ApplyTerrainPaint is given a {} x {} splat map of {} bytes", splat.Width, splat.Height, splat.Texels.size());
		// M54 (decision 3G): without a second map, the first map's four layers; with one of the first's size, eight.
		const bool second = splat2.Width != 0 || splat2.Height != 0;
		const uint32_t layers = second ? MaxTerrainLayers : Utils::SplatMapLayers;
		ENGINE_CORE_ASSERT(stroke.Layer < layers, "Paint's layer {} is past the splat maps' {} layers", stroke.Layer, layers);
		ENGINE_CORE_ASSERT(!second || (splat2.Width == splat.Width && splat2.Height == splat.Height && splat2.Texels.size() == splat.Texels.size()),
			"ApplyTerrainPaint is given a {} x {} second splat map of {} bytes beside a {} x {} map", splat2.Width, splat2.Height, splat2.Texels.size(), splat.Width,
			splat.Height);
		ENGINE_CORE_ASSERT(extent.Size.x > 0.0f && extent.Size.y > 0.0f, "ApplyTerrainPaint is given an empty terrain");
		const double sizeX = static_cast<double>(extent.Size.x);
		const double sizeZ = static_cast<double>(extent.Size.y);
		const double width = static_cast<double>(splat.Width);
		const double height = static_cast<double>(splat.Height);
		const double radius = static_cast<double>(stroke.Radius);
		const double radiusSquared = radius * radius;
		const double strength = static_cast<double>(stroke.Strength);
		for (const glm::vec2 point : stroke.Points)
		{
			const double centreX = static_cast<double>(point.x);
			const double centreZ = static_cast<double>(point.y);
			// Texel (x, y) covers ((x + 0.5) Size.x / W, (y + 0.5) Size.y / H).
			const auto rangeX = Utils::GetBrushIndexRange(centreX, radius, sizeX / width, 0.5 * sizeX / width, splat.Width);
			const auto rangeY = Utils::GetBrushIndexRange(centreZ, radius, sizeZ / height, 0.5 * sizeZ / height, splat.Height);
			if (!rangeX.has_value() || !rangeY.has_value())
				continue;
			for (uint32_t y = rangeY->first; y <= rangeY->second; ++y)
			{
				const double distanceZ = (static_cast<double>(y) + 0.5) * sizeZ / height - centreZ;
				for (uint32_t x = rangeX->first; x <= rangeX->second; ++x)
				{
					const double distanceX = (static_cast<double>(x) + 0.5) * sizeX / width - centreX;
					const double weight = Utils::GetBrushWeight(distanceX * distanceX + distanceZ * distanceZ, radiusSquared);
					if (weight == 0.0)
						continue;
					// The texel's weights: layer c of the first map's channel c, layer 4 + c of the second's.
					const size_t offset = (x + static_cast<size_t>(splat.Width) * y) * Utils::SplatTexelBytes;
					std::array<uint32_t, MaxTerrainLayers> weights{};
					for (uint32_t layer = 0; layer < layers; ++layer)
					{
						const std::vector<uint8_t>& texels = layer < Utils::SplatMapLayers ? splat.Texels : splat2.Texels;
						weights[layer] = texels[offset + layer % Utils::SplatMapLayers];
					}
					Utils::PaintWeights(std::span<uint32_t>(weights.data(), layers), stroke.Layer, strength * weight);
					for (uint32_t layer = 0; layer < layers; ++layer)
					{
						std::vector<uint8_t>& texels = layer < Utils::SplatMapLayers ? splat.Texels : splat2.Texels;
						texels[offset + layer % Utils::SplatMapLayers] = static_cast<uint8_t>(weights[layer]);
					}
				}
			}
		}
	}

	Result<TerrainEditResult> EditTerrain(EditorContext& editor, OpenSceneId scene, UUID entity, const TerrainStroke& stroke)
	{
		if (!editor.HasProject())
			return MakeError(ErrorCode::InvalidState, "terrain.edit needs an open project");
		if (editor.FindScene(scene) == nullptr)
			return MakeError(ErrorCode::NotFound, "no open scene has the id {}", scene);
		// The stroke addresses its scene for its whole stretch: the entity, the SceneEdit and the undo step are that scene's.
		Scope<EditorSceneTargetScope> target;
		if (editor.GetAddressedSceneId() != scene)
		{
			ENGINE_TRY_ASSIGN(target, EditorSceneTargetScope::Begin(editor, scene));
		}
		// No run-time edits (a kept limit, Backlog §6): a play session runs the assets the edit would rewrite.
		if (editor.GetPlay().IsPlaying())
		{
			return std::unexpected(Error(ErrorCode::InvalidState, "terrains are edited in the edit scene, and the editor is playing")
					.WithHint("stop playing (play.stop), then edit the terrain"));
		}
		Scene& edited = editor.GetScene();
		const Entity found = edited.FindEntityByID(entity);
		if (!found.IsValid())
			return MakeError(ErrorCode::NotFound, "no entity of the scene has the id {}", entity.ToString());
		const std::string entityPath = edited.GetEntityPath(found);
		const TerrainComponent* terrain = found.TryGetComponent<TerrainComponent>();
		if (terrain == nullptr)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("'{}' has no Terrain", entityPath))
					.WithHint("terrain.edit sculpts and paints an entity holding a Terrain component"));
		}
		const TerrainExtent extent{ .Size = terrain->Size, .HeightScale = terrain->HeightScale };
		if (!(extent.Size.x > 0.0f && extent.Size.y > 0.0f && extent.HeightScale > 0.0f) || !std::isfinite(extent.Size.x) || !std::isfinite(extent.Size.y)
			|| !std::isfinite(extent.HeightScale))
		{
			return MakeError(ErrorCode::InvalidArgument, "the Terrain of '{}' has the Size ({}, {}) and the HeightScale {}, which hold no surface", entityPath, extent.Size.x,
				extent.Size.y, extent.HeightScale);
		}
		ENGINE_TRY(Utils::ValidateTerrainStroke(stroke, extent));

		const bool paint = stroke.Tool == TerrainTool::Paint;
		ENGINE_TRY_ASSIGN(Utils::TerrainWrite write,
			paint ? Utils::PlanPaint(editor, found, *terrain, extent, stroke, entityPath) : Utils::PlanSculpt(editor, *terrain, extent, stroke, entityPath));
		if (write.Edits.empty())
			return write.Result;

		// One undo step: the files, their import now (so a failure is this call's and rolls the files back with the
		// transaction), and the new splat map's assignment.
		const std::string label = paint ? "Paint Terrain" : "Sculpt Terrain";
		EditorTransaction transaction(editor, label);
		ENGINE_TRY(editor.Execute(CreateScope<AssetEditCommand>(label, std::move(write.Edits))));
		EditorAssetManager& assets = editor.GetAssets();
		if (!assets.AreReloadsDeferred())
		{
			for (const Utils::TerrainReimport& reimported : write.Reimported)
			{
				const Result<AssetImportOutcome> imported = assets.Reimport(reimported.Handle);
				if (!imported.has_value())
					return std::unexpected(Error(imported.error()).WithContext(std::format("importing '{}'", reimported.Path)));
			}
		}
		if (write.AssignedSplatMap.has_value() || write.AssignedSplatMap2.has_value())
		{
			SceneEdit edit(editor, label);
			const std::optional<AssetHandle> splatMap = write.AssignedSplatMap;
			const std::optional<AssetHandle> splatMap2 = write.AssignedSplatMap2;
			edited.FindEntityByID(entity).Patch<TerrainComponent>([splatMap, splatMap2](TerrainComponent& component)
			{
				if (splatMap.has_value())
					component.SplatMap = TypedAssetHandle<AssetType::Texture>(*splatMap);
				if (splatMap2.has_value())
					component.SplatMap2 = TypedAssetHandle<AssetType::Texture>(*splatMap2);
			});
			ENGINE_TRY(edit.Commit());
		}
		static_cast<void>(transaction.Commit());
		ENGINE_INFO("{} the Terrain of '{}': {} {} changed in '{}'{}", paint ? "Painted" : "Sculpted", entityPath, write.Result.Changed, paint ? "texel(s)" : "sample(s)",
			write.Result.Path, write.Result.SplatMap2.empty() ? std::string() : std::format(" and '{}'", write.Result.SplatMap2));
		return write.Result;
	}

}
