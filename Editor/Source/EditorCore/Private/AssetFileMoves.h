#pragma once

#include "EditorCore/Automation/ProvenanceRecorder.h"
#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/VfsPath.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// What AssetMoveCommand and AssetDeleteCommand share: applying a planned list of renames through EditorContext's write path
// atomically, in either direction (Command.h: a failed step restores the steps before it), and naming the assets that
// found an asset by its path (EditorAssetManager::GetPathDependents). The rollbacks below rely on a failed
// EditorContext::MoveProjectFile having moved nothing, which also holds when the move happened but its provenance could
// not be saved: the call moves the file back itself (Docs/Decisions/0085-phase-12-setup.md decision 1 (c)). A rename taken
// back, by a rollback or an undo, puts back the provenance entries its files had before (MoveProjectFileRestoring): a
// move into Library/Trash/ forgot them (§13.12 rule 3), and a move carries an entry with its own request's attribution.

namespace Engine {

	class EditorAssetManager;
	class EditorContext;

	namespace Utils {

		// What ApplyAssetFileMoves did, which RevertAssetFileMoves takes back.
		struct AppliedAssetFileMoves
		{
			std::vector<VfsPath> CreatedDirectories{}; // the folders the renames created, deepest first
			// The provenance entries at or below each move's From before the renames, as recorded (none without a writable
			// project): what a rename taken back puts back.
			std::vector<ProvenanceEntry> Entries{};
		};

		// Renames every move From -> To in order (EditorContext::MoveProjectFile, which creates destination folders) and
		// returns what RevertAssetFileMoves needs. When one fails, the renames before it are moved back, newest first, with
		// the entries their files had (EditorContext::MoveProjectFileRestoring), the folders they created are removed, and its
		// error is returned with the context "executing '<label>'".
		[[nodiscard]] Result<AppliedAssetFileMoves> ApplyAssetFileMoves(EditorContext& context, std::span<const AssetFileMove> moves,
			std::string_view label);

		// Renames every move To -> From in reverse order, each with the entries `entries` holds for its From
		// (EditorContext::MoveProjectFileRestoring), then removes `createdDirectories` while they are empty, deepest first, so
		// Execute then Undo leaves the folders and the provenance as they were (§12.3); `createdDirectories` and `entries` are
		// what ApplyAssetFileMoves returned. A folder something else was put into stays, and one that cannot be removed is
		// logged at Warn. When a rename fails, the renames already reverted are applied again with the entries their files
		// had at To, so everything stays moved, and its error is returned with the context "undoing '<label>'".
		[[nodiscard]] Status RevertAssetFileMoves(EditorContext& context, std::span<const AssetFileMove> moves, std::span<const VfsPath> createdDirectories,
			std::span<const ProvenanceEntry> entries, std::string_view label);

		// "'Assets/Models/Track.gltf', 'Assets/Models/Kart.gltf'": the readable references of `handles`, quoted, in order.
		[[nodiscard]] std::string FormatAssetList(const EditorAssetManager& assets, std::span<const AssetHandle> handles);

		// The project-relative text of the source of the registered asset `handle` ("Assets/Red.material"), or its handle's
		// hex digits when it is not registered.
		[[nodiscard]] std::string GetAssetSourceText(const EditorAssetManager& assets, AssetHandle handle);

	}

}
