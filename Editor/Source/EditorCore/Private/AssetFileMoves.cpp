#include "EditorPCH.h"
#include "EditorCore/Private/AssetFileMoves.h"

#include "EditorCore/Automation/ProvenanceRecorder.h"
#include "EditorCore/EditorContext.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VirtualFileSystem.h"

#include <algorithm>
#include <functional>
#include <iterator>

namespace Engine {

	namespace Utils {

		// Removes each of `directories` (deepest first) while it is empty: the folders a set of renames created.
		static void RemoveCreatedDirectories(EditorContext& context, std::span<const VfsPath> directories, std::string_view label)
		{
			for (const VfsPath& directory : directories)
			{
				const Result<std::vector<VfsEntry>> entries = context.GetVfs().List(directory, false);
				if (!entries.has_value() || !entries->empty())
					continue; // gone already, or something else was put into it: it stays
				if (Status removed = context.RemoveProjectFile(directory); !removed)
					ENGINE_WARN("'{}' could not remove the folder '{}' it created: {}", label, directory.ToString(), removed.error().ToString());
			}
		}

		// The provenance entries at or below each of `moves`' `side` (From or To), as the record holds them now; none without
		// a writable project.
		static std::vector<ProvenanceEntry> FindMoveEntries(const EditorContext& context, std::span<const AssetFileMove> moves, VfsPath AssetFileMove::* side)
		{
			const ProvenanceRecorder* provenance = context.GetProvenance();
			if (provenance == nullptr)
				return {};
			std::vector<ProvenanceEntry> found;
			for (const AssetFileMove& move : moves)
			{
				std::vector<ProvenanceEntry> entries = provenance->FindAtOrBelow((move.*side).GetPath());
				found.insert(found.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
			}
			return found;
		}

		// The entries of `entries` at or below `path`.
		static std::vector<ProvenanceEntry> SelectEntries(std::span<const ProvenanceEntry> entries, const VfsPath& path)
		{
			std::vector<ProvenanceEntry> selected;
			for (const ProvenanceEntry& entry : entries)
			{
				if (ProvenanceRecorder::IsAtOrBelow(entry.Path, path.GetPath()))
					selected.push_back(entry);
			}
			return selected;
		}

		Result<AppliedAssetFileMoves> ApplyAssetFileMoves(EditorContext& context, std::span<const AssetFileMove> moves, std::string_view label)
		{
			AppliedAssetFileMoves applied{ .CreatedDirectories = {}, .Entries = FindMoveEntries(context, moves, &AssetFileMove::From) };
			std::vector<VfsPath>& created = applied.CreatedDirectories;
			for (size_t index = 0; index < moves.size(); ++index)
			{
				// The destination's missing folders, which MoveProjectFile creates.
				std::vector<VfsPath> missing;
				for (VfsPath directory = moves[index].To.GetParent(); !directory.IsRoot() && !context.GetVfs().Exists(directory); directory = directory.GetParent())
					missing.push_back(directory);
				Status moved = context.MoveProjectFile(moves[index].From, moves[index].To);
				if (moved)
				{
					created.insert(created.end(), missing.begin(), missing.end());
					continue;
				}
				for (size_t restored = index; restored > 0; --restored)
				{
					const AssetFileMove& move = moves[restored - 1];
					if (Status back = context.MoveProjectFileRestoring(move.To, move.From, SelectEntries(applied.Entries, move.From)); !back)
						ENGINE_ERROR("'{}' could not move '{}' back after a failed move: {}", label, move.To.ToString(), back.error().ToString());
				}
				std::ranges::stable_sort(created, std::greater<>(), [](const VfsPath& directory)
				{
					return directory.GetPath().size();
				});
				RemoveCreatedDirectories(context, created, label);
				return std::unexpected(std::move(moved).error().WithContext(std::format("executing '{}'", label)));
			}
			// Deepest first: a folder's path is longer than its parent's.
			std::ranges::stable_sort(created, std::greater<>(), [](const VfsPath& directory)
			{
				return directory.GetPath().size();
			});
			return applied;
		}

		Status RevertAssetFileMoves(EditorContext& context, std::span<const AssetFileMove> moves, std::span<const VfsPath> createdDirectories,
			std::span<const ProvenanceEntry> entries, std::string_view label)
		{
			// The entries the files have at To now, which a rename applied again after a failed one gets back.
			const std::vector<ProvenanceEntry> applied = FindMoveEntries(context, moves, &AssetFileMove::To);
			for (size_t index = moves.size(); index > 0; --index)
			{
				const AssetFileMove& reverted = moves[index - 1];
				Status moved = context.MoveProjectFileRestoring(reverted.To, reverted.From, SelectEntries(entries, reverted.From));
				if (moved)
					continue;
				for (size_t reapplied = index; reapplied < moves.size(); ++reapplied)
				{
					const AssetFileMove& move = moves[reapplied];
					if (Status again = context.MoveProjectFileRestoring(move.From, move.To, SelectEntries(applied, move.To)); !again)
						ENGINE_ERROR("'{}' could not move '{}' again after a failed undo: {}", label, move.From.ToString(), again.error().ToString());
				}
				return std::unexpected(std::move(moved).error().WithContext(std::format("undoing '{}'", label)));
			}
			RemoveCreatedDirectories(context, createdDirectories, label);
			return {};
		}

		std::string FormatAssetList(const EditorAssetManager& assets, std::span<const AssetHandle> handles)
		{
			std::string text;
			for (const AssetHandle handle : handles)
			{
				if (!text.empty())
					text += ", ";
				const std::string path = assets.GetReferencePath(handle);
				text += std::format("'{}'", path.empty() ? handle.ToString() : path);
			}
			return text;
		}

		std::string GetAssetSourceText(const EditorAssetManager& assets, AssetHandle handle)
		{
			const AssetRecord* record = assets.GetRegistry().Find(handle);
			if (record == nullptr)
				return handle.ToString();
			return std::string(record->SourcePath.GetPath());
		}

	}

}
