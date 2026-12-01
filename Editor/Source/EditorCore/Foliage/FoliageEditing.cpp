#include "EditorPCH.h"
#include "EditorCore/Foliage/FoliageEditing.h"

#include "EditorCore/Commands/AssetEditCommand.h"
#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Private/EditorFileError.h"
#include "Engine/Asset/AssetMetadata.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Foliage editing (FoliageEditing.h; Docs/Decisions/0068-m49-scatter.md decision 3C), terrain.edit's model
// (EditorCore/Terrain/TerrainEditing.cpp).

namespace Engine {

	namespace Utils {

		// The most `-<n>` suffixes a first edit tries for its instances' file name.
		constexpr uint32_t MaxFoliageNameSuffix = 1000;

		[[nodiscard]] static Error RefuseStroke(std::string_view pointer, std::string message)
		{
			ErrorLocation location;
			location.JsonPointer = std::string(pointer);
			return Error(ErrorCode::InvalidArgument, std::move(message)).WithLocation(std::move(location));
		}

		[[nodiscard]] static Status ValidateFoliageStroke(const FoliageStroke& stroke)
		{
			const bool needsPoints = stroke.Tool == FoliageTool::Paint || stroke.Tool == FoliageTool::Place || stroke.Tool == FoliageTool::Erase;
			const bool takesPoints = needsPoints || stroke.Tool == FoliageTool::Snap;
			if (!takesPoints && !stroke.Points.empty())
				return std::unexpected(RefuseStroke("/points", std::format("{} takes no points, but the stroke holds {}", GetFoliageToolLabel(stroke.Tool), stroke.Points.size())));
			if (needsPoints && stroke.Points.empty())
				return std::unexpected(RefuseStroke("/points", std::format("{} needs 1 to {} points", GetFoliageToolLabel(stroke.Tool), MaxFoliageStrokePoints)));
			if (stroke.Points.size() > MaxFoliageStrokePoints)
				return std::unexpected(RefuseStroke("/points", std::format("a foliage stroke holds at most {} points, not {}", MaxFoliageStrokePoints, stroke.Points.size())));
			for (size_t index = 0; index < stroke.Points.size(); ++index)
			{
				if (!std::isfinite(stroke.Points[index].x) || !std::isfinite(stroke.Points[index].y))
					return std::unexpected(RefuseStroke(std::format("/points/{}", index), std::format("point {} of the stroke is not finite", index)));
				// No instance stands farther out (ValidateFoliageData), and placement's grid indices stay in range.
				if (std::abs(stroke.Points[index].x) > MaxFoliageCoordinate || std::abs(stroke.Points[index].y) > MaxFoliageCoordinate)
				{
					return std::unexpected(RefuseStroke(std::format("/points/{}", index),
						std::format("point {} of the stroke, ({}, {}) in the terrain's local XZ plane, lies more than {} m from the terrain's origin", index,
							stroke.Points[index].x, stroke.Points[index].y, MaxFoliageCoordinate)));
				}
			}
			if (!(stroke.Radius >= MinFoliageBrushRadius && stroke.Radius <= MaxFoliageBrushRadius))
			{
				return std::unexpected(RefuseStroke("/radius",
					std::format("the brush's radius is {} m; it must be at least {} m and at most {} m", stroke.Radius, MinFoliageBrushRadius, MaxFoliageBrushRadius)));
			}
			if (!(stroke.Strength >= 0.0f && stroke.Strength <= 1.0f))
				return std::unexpected(RefuseStroke("/strength", std::format("the stroke's strength is {}; it must be from 0 to 1", stroke.Strength)));
			return {};
		}

		// The project source of a main asset of type `type` named by `field` of the Foliage's or Terrain's entity.
		[[nodiscard]] static Result<const AssetRecord*> FindFoliageSource(const EditorAssetManager& assets, AssetHandle handle, AssetType type,
			std::string_view field, std::string_view entityPath)
		{
			if (IsBuiltinAssetHandle(handle) || assets.GetBuiltins().Find(handle) != nullptr)
			{
				return MakeError(ErrorCode::InvalidArgument, "the {} of '{}' is the built-in '{}', which foliage.edit cannot read or change", field, entityPath,
					assets.GetReferencePath(handle));
			}
			const AssetRecord* record = assets.GetRegistry().Find(handle);
			if (record == nullptr)
			{
				return std::unexpected(Error(ErrorCode::NotFound, std::format("the {} {} of '{}' is not an asset of the project", field, handle.ToString(), entityPath))
						.WithHint("assign one of the project's assets to the field"));
			}
			if (record->Metadata.Kind != AssetMetaKind::Asset || record->Metadata.Handle != handle || record->Metadata.Type != type)
			{
				return MakeError(ErrorCode::InvalidArgument, "the {} of '{}' is '{}', not a {} source", field, entityPath, assets.GetReferencePath(handle),
					AssetTypeToString(type));
			}
			return record;
		}

		// The bytes of a project source. Errors: NotFound for a missing file (naming `field`); the read's.
		[[nodiscard]] static Result<Buffer> ReadSourceBytes(EditorContext& editor, const VfsPath& path, std::string_view field, std::string_view entityPath)
		{
			Result<Buffer> bytes = editor.GetVfs().ReadFile(path);
			if (bytes.has_value())
				return std::move(*bytes);
			if (bytes.error().GetCode() == ErrorCode::NotFound)
				return MakeError(ErrorCode::NotFound, "the {} source '{}' of '{}' does not exist", field, path.GetPath(), entityPath);
			return std::unexpected(ToEditorFileError(std::move(bytes).error()));
		}

		// The first free `<stem>.<entity id>[-<n>].foliage` beside the heightfield.
		[[nodiscard]] static Result<VfsPath> FindFreeFoliagePath(const VirtualFileSystem& vfs, const VfsPath& heightfield, UUID entity)
		{
			const VfsPath folder = heightfield.GetParent();
			const std::string stem = std::format("{}.{}", heightfield.GetStem(), entity.ToString());
			for (uint32_t suffix = 1; suffix <= MaxFoliageNameSuffix; ++suffix)
			{
				const std::string name = suffix == 1 ? std::format("{}.foliage", stem) : std::format("{}-{}.foliage", stem, suffix);
				ENGINE_TRY_ASSIGN(const VfsPath path, folder.Join(name));
				ENGINE_TRY_ASSIGN(const VfsPath meta, GetMetaPath(path));
				if (!vfs.Exists(path) && !vfs.Exists(meta))
					return path;
			}
			return MakeError(ErrorCode::AlreadyExists, "every foliage file name of the Foliage {} beside '{}' is taken", entity.ToString(), heightfield.GetPath());
		}

		// The terrain a stroke places on: its heightfield, its source's path (naming a first edit's file) and its splat maps
		// (M54: SplatMap and SplatMap2, map m weighing layers 4m to 4m + 3).
		struct FoliageTerrain
		{
			VfsPath HeightfieldPath{};
			HeightfieldData Heightfield{};
			std::vector<TerrainSplatImage> SplatMaps{};
		};

		// The splat map `handle`, the Terrain's field `field` (SplatMap or SplatMap2), as RGBA8 texels.
		[[nodiscard]] static Result<TerrainSplatImage> ReadFoliageSplatMap(EditorContext& editor, AssetHandle handle, std::string_view field,
			std::string_view entityPath)
		{
			ENGINE_TRY_ASSIGN(const AssetRecord* splat, FindFoliageSource(editor.GetAssets(), handle, AssetType::Texture, std::format("Terrain's {}", field), entityPath));
			if (splat->SourcePath.GetExtension() != ".png")
			{
				return std::unexpected(Error(ErrorCode::InvalidArgument,
					std::format("the {} '{}' of the Terrain of '{}' is not a .png, the splat maps foliage.edit reads", field, splat->SourcePath.GetPath(), entityPath))
						.WithHint(std::format("clear the Terrain's {}, and terrain.edit's first paint makes a .png splat map", field)));
			}
			ENGINE_TRY_ASSIGN(const Buffer png, ReadSourceBytes(editor, splat->SourcePath, field, entityPath));
			Result<Image> image = DecodePng(png);
			if (!image.has_value())
			{
				return std::unexpected(Error(ErrorCode::ImportFailed, std::format("'{}' cannot be read as a PNG: {}", splat->SourcePath.GetPath(), image.error().GetMessageText()))
						.WithHint("project.validate reports what is wrong with the file; replace it, then edit again"));
			}
			TerrainSplatImage map{ .Width = image->Width, .Height = image->Height, .Texels = {} };
			map.Texels.resize(image->Pixels.size());
			std::ranges::transform(image->Pixels, map.Texels.begin(), [](std::byte value)
			{
				return static_cast<uint8_t>(value);
			});
			return map;
		}

		[[nodiscard]] static Result<FoliageTerrain> ReadFoliageTerrain(EditorContext& editor, const TerrainComponent& terrain, bool withSplatMap,
			std::string_view entityPath)
		{
			EditorAssetManager& assets = editor.GetAssets();
			const AssetHandle handle = terrain.Heightfield.GetHandle();
			if (!handle.IsValid())
			{
				return std::unexpected(Error(ErrorCode::NotFound, std::format("the Terrain of '{}' has no Heightfield, so its foliage has no surface", entityPath))
						.WithHint("assign one: asset.create {type: \"Heightfield\"} makes a flat heightfield, terrain.importHeightmap converts a heightmap"));
			}
			FoliageTerrain result;
			ENGINE_TRY_ASSIGN(const AssetRecord* record, FindFoliageSource(assets, handle, AssetType::Heightfield, "Terrain's Heightfield", entityPath));
			result.HeightfieldPath = record->SourcePath;
			ENGINE_TRY_ASSIGN(const Buffer bytes, ReadSourceBytes(editor, result.HeightfieldPath, "Heightfield", entityPath));
			Result<HeightfieldData> heightfield = ReadHeightfieldSource(bytes);
			if (!heightfield.has_value())
			{
				return std::unexpected(Error(ErrorCode::ImportFailed,
					std::format("'{}' cannot be read as a heightfield: {}", result.HeightfieldPath.GetPath(), heightfield.error().GetMessageText()))
						.WithHint("project.validate reports what is wrong with the file; reimport or recreate it, then edit again"));
			}
			result.Heightfield = std::move(*heightfield);
			// Without the first map the terrain draws layer 0 alone, whatever SplatMap2 holds (Asset/TerrainLayers.h's rule).
			const AssetHandle splatHandle = terrain.SplatMap.GetHandle();
			if (!withSplatMap || !splatHandle.IsValid())
				return result;
			ENGINE_TRY_ASSIGN(TerrainSplatImage first, ReadFoliageSplatMap(editor, splatHandle, "SplatMap", entityPath));
			result.SplatMaps.push_back(std::move(first));
			// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3G): the second map weighs layers 4 to 7.
			if (const AssetHandle splat2Handle = terrain.SplatMap2.GetHandle(); splat2Handle.IsValid())
			{
				ENGINE_TRY_ASSIGN(TerrainSplatImage second, ReadFoliageSplatMap(editor, splat2Handle, "SplatMap2", entityPath));
				result.SplatMaps.push_back(std::move(second));
			}
			return result;
		}

	}

	std::string_view GetFoliageToolLabel(FoliageTool tool)
	{
		switch (tool)
		{
			case FoliageTool::Fill:  return "Fill Foliage";
			case FoliageTool::Paint: return "Paint Foliage";
			case FoliageTool::Place: return "Place Foliage";
			case FoliageTool::Erase: return "Erase Foliage";
			case FoliageTool::Snap:  return "Snap Foliage";
			case FoliageTool::Clear: return "Clear Foliage";
		}
		return "Edit Foliage";
	}

	Result<FoliageEditResult> EditFoliage(EditorContext& editor, OpenSceneId scene, UUID entity, const FoliageStroke& stroke)
	{
		if (!editor.HasProject())
			return MakeError(ErrorCode::InvalidState, "foliage.edit needs an open project");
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
			return std::unexpected(Error(ErrorCode::InvalidState, "foliage is edited in the edit scene, and the editor is playing")
					.WithHint("stop playing (play.stop), then edit the foliage"));
		}
		Scene& edited = editor.GetScene();
		const Entity found = edited.FindEntityByID(entity);
		if (!found.IsValid())
			return MakeError(ErrorCode::NotFound, "no entity of the scene has the id {}", entity.ToString());
		const std::string entityPath = edited.GetEntityPath(found);
		const FoliageComponent* foliage = found.TryGetComponent<FoliageComponent>();
		const TerrainComponent* terrain = found.TryGetComponent<TerrainComponent>();
		if (foliage == nullptr || terrain == nullptr)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("'{}' has no {}", entityPath, foliage == nullptr ? "Foliage" : "Terrain"))
					.WithHint("foliage.edit places the instances of an entity holding a Terrain and a Foliage component"));
		}
		ENGINE_TRY(Utils::ValidateFoliageStroke(stroke));
		if (stroke.Layer >= foliage->Layers.size())
		{
			return std::unexpected(Utils::RefuseStroke("/layer",
				std::format("the Foliage of '{}' has {} layer(s), so there is no layer {}", entityPath, foliage->Layers.size(), stroke.Layer)));
		}
		const FoliageLayer& layer = foliage->Layers[stroke.Layer];
		if (!layer.Mesh.GetHandle().IsValid())
		{
			return std::unexpected(Utils::RefuseStroke("/layer",
				std::format("layer {} of the Foliage of '{}' has no Mesh, so its instances would draw nothing", stroke.Layer, entityPath))
					.WithHint("set the layer's Mesh first (entity.update)"));
		}
		const TerrainExtent extent{ .Size = terrain->Size, .HeightScale = terrain->HeightScale };
		if (!(extent.Size.x > 0.0f && extent.Size.y > 0.0f && extent.HeightScale > 0.0f) || !std::isfinite(extent.Size.x) || !std::isfinite(extent.Size.y)
			|| !std::isfinite(extent.HeightScale))
		{
			return MakeError(ErrorCode::InvalidArgument, "the Terrain of '{}' has the Size ({}, {}) and the HeightScale {}, which hold no surface", entityPath, extent.Size.x,
				extent.Size.y, extent.HeightScale);
		}
		const bool sampleDensity = stroke.Tool == FoliageTool::Fill || stroke.Tool == FoliageTool::Paint;
		ENGINE_TRY_ASSIGN(const Utils::FoliageTerrain surface, Utils::ReadFoliageTerrain(editor, *terrain, sampleDensity, entityPath));

		// The instances as they are on disk, or an empty set at a new path for a first edit.
		EditorAssetManager& assets = editor.GetAssets();
		FoliageEditResult result;
		FoliageData data;
		std::optional<Buffer> beforeBytes;
		std::optional<AssetMetadata> created;
		VfsPath path;
		AssetHandle instancesHandle = foliage->Instances.GetHandle();
		if (instancesHandle.IsValid())
		{
			ENGINE_TRY_ASSIGN(const AssetRecord* record, Utils::FindFoliageSource(assets, instancesHandle, AssetType::Foliage, "Foliage's Instances", entityPath));
			path = record->SourcePath;
			ENGINE_TRY_ASSIGN(Buffer bytes, Utils::ReadSourceBytes(editor, path, "Instances", entityPath));
			Result<FoliageData> read = ReadFoliageSource(bytes);
			if (!read.has_value())
			{
				return std::unexpected(Error(ErrorCode::ImportFailed, std::format("'{}' cannot be read as foliage instances: {}", path.GetPath(), read.error().GetMessageText()))
						.WithHint("project.validate reports what is wrong with the file; recreate it (asset.create {type: \"Foliage\"}), then edit again"));
			}
			data = std::move(*read);
			beforeBytes = std::move(bytes);
		}
		else
		{
			ENGINE_TRY_ASSIGN(path, Utils::FindFreeFoliagePath(editor.GetVfs(), surface.HeightfieldPath, entity));
			ENGINE_TRY_ASSIGN(AssetMetadata metadata, assets.CreateMetadata(path));
			instancesHandle = metadata.Handle;
			created = std::move(metadata);
			result.CreatedInstances = true;
		}
		result.Path = std::string(path.GetPath());

		const FoliageTerrainInputs inputs{ .Heightfield = &surface.Heightfield,
			.Extent = extent,
			.LayerCount = static_cast<uint32_t>(terrain->Layers.size()),
			.SplatMaps = surface.SplatMaps };
		if (data.Layers.size() <= stroke.Layer)
			data.Layers.resize(static_cast<size_t>(stroke.Layer) + 1);
		// The layer may hold what the other layers leave of one asset's instances, checked as the stroke makes them.
		const size_t others = CountFoliageInstances(data) - data.Layers[stroke.Layer].size();
		const size_t layerLimit = others < MaxFoliageInstances ? MaxFoliageInstances - others : 0;
		Result<FoliageStrokeCounts> counts = ApplyFoliageStroke(data.Layers[stroke.Layer], layer, inputs, stroke, layerLimit);
		if (!counts.has_value())
			return std::unexpected(std::move(counts).error());
		result.Added = counts->Added;
		result.Removed = counts->Removed;
		result.Moved = counts->Moved;
		CanonicalizeFoliageData(data);
		const size_t total = CountFoliageInstances(data);
		if (total > MaxFoliageInstances)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument,
				std::format("the stroke would leave the Foliage of '{}' with {} instances, more than the {} one asset holds", entityPath, total, MaxFoliageInstances))
					.WithHint("raise the layer's Spacing, lower its LayerDensities, or split the scatter over several terrains"));
		}
		result.Instances = static_cast<uint32_t>(total);
		Buffer after = WriteFoliageSource(data);
		if (!created.has_value() && beforeBytes.has_value() && *beforeBytes == after)
			return result;

		// One undo step: the files, their import now (so a failure is this call's and rolls the files back with the
		// transaction), and the new instances' assignment.
		const std::string label(GetFoliageToolLabel(stroke.Tool));
		std::vector<AssetFileEdit> edits;
		edits.push_back(AssetFileEdit{ .Path = path, .Kind = AssetFileKind::File, .Before = std::move(beforeBytes), .After = std::move(after) });
		if (created.has_value())
		{
			ENGINE_TRY_ASSIGN(const VfsPath metaPath, GetMetaPath(path));
			const std::string metaText = SerializeAssetMetadata(*created);
			const std::span<const std::byte> metaBytes = AsBytes(metaText);
			edits.push_back(AssetFileEdit{ .Path = metaPath, .Kind = AssetFileKind::File, .Before = std::nullopt, .After = Buffer(metaBytes.begin(), metaBytes.end()) });
		}
		EditorTransaction transaction(editor, label);
		ENGINE_TRY(editor.Execute(CreateScope<AssetEditCommand>(label, std::move(edits))));
		if (!assets.AreReloadsDeferred())
		{
			const Result<AssetImportOutcome> imported = assets.Reimport(instancesHandle);
			if (!imported.has_value())
				return std::unexpected(Error(imported.error()).WithContext(std::format("importing '{}'", result.Path)));
		}
		if (created.has_value())
		{
			SceneEdit edit(editor, label);
			const AssetHandle assigned = instancesHandle;
			edited.FindEntityByID(entity).Patch<FoliageComponent>([assigned](FoliageComponent& component)
			{
				component.Instances = TypedAssetHandle<AssetType::Foliage>(assigned);
			});
			ENGINE_TRY(edit.Commit());
		}
		static_cast<void>(transaction.Commit());
		ENGINE_INFO("{} on layer {} of the Foliage of '{}': {} added, {} removed, {} moved; {} instance(s) in '{}'", label, stroke.Layer, entityPath, result.Added,
			result.Removed, result.Moved, result.Instances, result.Path);
		return result;
	}

}
