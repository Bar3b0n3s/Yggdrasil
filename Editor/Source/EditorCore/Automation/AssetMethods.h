#pragma once

#include "EditorCore/Automation/AutomationTypes.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/AssetType.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Reflection/VariantValue.h"

#include <cstdint>
#include <string>
#include <vector>

// asset.* (Architecture §13.5, eleven methods), frozen by the M6 contract. Conventions as in MethodRegistry.h: the JSON key
// is the member name with a lower-case first letter unless commented; enums are case-insensitive and echoed canonically.
// Every "asset" param is an AssetReference (§7.1: 16 hex digits, "Assets/..." with an optional "#<sub-asset key>", or an
// engine path); every result names assets as AssetSummary {id, path, type}. Every call that takes a path first refreshes
// the registry (§7.3: "every automation call that takes a path refreshes first, so a just-written file never races the
// watcher"). File changes are AssetEditCommand, AssetMoveCommand and AssetDeleteCommand executed through
// EditorContext::Execute, so each mutation is one undo step labelled "[agent] ..." and its result carries undoIndex (0 in
// a dry run or a batch). Asset edits write through (ADR 0010): there are no dirty native assets.

namespace Engine {

	class EditorMethodContext;
	class MethodRegistry;
	class PendingOperation;
	class TypeRegistry;

	// Registry struct "AssetDiagnosticInfo": an AssetDiagnostic as asset methods report it.
	struct AssetDiagnosticInfo
	{
		DiagnosticSeverity Severity = DiagnosticSeverity::Error;
		std::string Code{};
		std::string Path{}; // project-relative or engine path
		std::string Message{};
		std::string Hint{};
	};

	// asset.list {dir?, type?, recursive?, subAssets?, limit?, cursor?}: registered assets whose source lies in `dir`
	// (project-relative, default "Assets"; with recursive, also below it), of `type` (None: every type), sorted by path, a
	// glTF's sub-assets right after it ("Assets/Track.glb#mesh:0:Straight"). Dependency files are never listed. Bounded
	// (§13.4): at most `limit` (1 to 1000) entries per call; nextCursor continues. M17 friction F02 (additive): a `dir` of
	// "engine://" or a folder below it ("engine://Environments") lists the built-in assets of the BuiltinAssetCatalog
	// (Resources/EngineAssets.json) below it instead, as the same {id, path, type} summaries sorted by path (a built-in has
	// no sub-assets); every other scheme stays refused.
	struct AssetListParams
	{
		std::string Dir = "Assets";
		AssetType Type = AssetType::None;
		bool Recursive = true;
		bool SubAssets = true;
		uint32_t Limit = 100;
		std::string Cursor{}; // empty: from the start; otherwise a previous nextCursor
	};

	struct AssetListResult
	{
		std::vector<AssetSummary> Assets{};
		std::string NextCursor{}; // empty when the listing is complete
		uint32_t Total = 0;       // matching assets over every page
	};

	// asset.info {asset}: metadata, dependencies, dependents and diagnostics (§13.5).
	struct AssetInfoParams
	{
		std::string Asset{};
	};

	struct AssetInfoResult
	{
		AssetSummary Asset{};
		std::string Source{};                       // the source file (project-relative; a sub-asset's is its source's); an engine path for built-ins
		std::string Importer{};                     // the .meta's importer id; empty for procedural built-ins
		uint32_t ImporterVersion = 0;               // the registered importer's current version
		VariantValue Settings{};                    // the .meta's import settings (null without settings)
		std::vector<AssetSummary> SubAssets{};      // of a main asset; empty for a sub-asset
		std::vector<AssetSummary> Dependencies{};   // what it references (AssetDependencyGraph), sorted by id
		std::vector<AssetSummary> Dependents{};     // what references it, sorted by id
		std::vector<std::string> DependencyFiles{}; // its dependency files (§6.4), project-relative, sorted
		std::vector<AssetDiagnosticInfo> Diagnostics{};
		AssetState State = AssetState::Unloaded; // registry enum "AssetState"
		uint32_t Version = 0;                    // AssetManager::GetVersion (saturating, ADR 0008 decision 8)
		// M53 (decision 3I; registered after Version): the size of the cooked artifact published for the asset
		// (EditorAssetManager::GetCookedSize; asset.info never imports), saturating at the uint32 range as Version does: 0 for
		// a procedural built-in, or an asset not imported yet or whose import failed with nothing published (a dependency
		// file is no asset asset.info names).
		uint32_t CookedBytes = 0;
		// A published font's atlas, {"atlasSize": FontData::AtlasWidth (atlases are square), "glyphs": the size of
		// FontData::IndexedGlyphs (each baked glyph once: the codepoint glyphs and those only shaping reaches)}; null for every
		// other asset and for a font with nothing published (a Variant, as session.info's scene: the registry has no optional
		// struct field; the ledger's amendment cef2a652).
		VariantValue Font{};
	};

	// asset.import {source, destDir, settings?, replace?} (§13.2 "Paths", §13.5): copies `source` into project-relative
	// `destDir` (created when missing) and registers it. `source` is a native path (absolute, read-only access) or a project
	// path. For a .gltf the dependency closure is copied too: every buffer and image URI, as the decoded relative paths of
	// GltfImporter::ListExternalUris (percent-decoded once and validated by GltfImporter's URI rule: relative, inside the
	// source's directory tree, no ':' or backslash), with its relative path preserved under destDir and a dependency meta
	// (§6.4: the copy is one batch, so the closure's images are dependencies, EditorAssetManager.h); nothing else is copied.
	// For a native source the copy refuses a source or closure file that is a symbolic link or a reparse point, or whose
	// canonical path (std::filesystem::weakly_canonical) does not lie under the source's canonical directory, so no file
	// outside that directory is ever read. `settings` is a partial object merged over the importer's defaults
	// (EditorAssetManager::MergeImportSettings). The copies and their metas are one AssetEditCommand (undo removes them),
	// then the asset is imported: a pending operation resolving when the import completed. A first import is not
	// dry-runnable (Unsupported, §13.4).
	//
	// World Tree brief 08 (art made outside the editor, refined over many passes): `replace: true` gives an imported asset
	// new bytes and keeps its handle. The destination, destDir/<the source's file name>, or destDir itself when it
	// names a registered source, must be an imported asset's source, whose importer also takes the new file's extension.
	// The new file is written over it; its .meta (handle, importer, sub-asset list) is kept, and its settings too unless
	// `settings` is given, which then replaces them as for a first import (merged over the importer's defaults). A glTF's
	// closure is copied as a first import copies it, relative to the destination: a file that is already this asset's
	// dependency is overwritten in place, keeping its dependency meta and handle; a new one is copied with a new dependency
	// meta; a file of the same bytes is left as it is; a different file that belongs to anything else (another asset, another
	// owner's dependency, a file without a .meta) is refused, so a replace never changes another asset's file. The files the
	// previous version referenced that the new one does not are left in place, never deleted (another asset may use them),
	// and listed. The replace is imported in memory first, in the dry-run sandbox (§13.4: the writes go to the overlay, the
	// import runs in memory, nothing is cached, published or recorded), where a dry run stops and reports it; a new file
	// whose import fails is refused, nothing written (the lead's review of brief 08: a replace never writes a file that
	// does not import). Only the files whose bytes change are written (with the .meta when the settings change), as one
	// AssetEditCommand whose undo restores every previous byte and whose redo writes the new ones again, each write
	// reimporting the asset; no file to change means no undo step. Then the asset is reimported as asset.reimport reimports
	// it, so prefabs nesting it and instances in open scenes follow in an undo step of their own. The importer keeps every
	// sub-asset handle whose key the new version still has (DeriveSubAssetHandle); the result lists the sub-assets kept,
	// added and removed, and project.validate reports what still references a removed one (ASSET_MISSING). `dryRun: true`
	// reports the same lists and files from the sandbox's import; it resolves at once.
	struct AssetImportParams
	{
		std::string Source{};
		std::string DestDir{};
		VariantValue Settings{}; // an object or null
		bool Replace = false;    // World Tree brief 08: replace an imported asset's source (see above)
	};

	// Registry struct "AssetSubAssetInfo": one sub-asset of a replaced source by its key (asset.import {replace: true}). A
	// removed sub-asset is reported as the previous .meta listed it, since no registry knows its handle any more.
	struct AssetSubAssetInfo
	{
		std::string Key{}; // "mesh:0:Strip" (GltfImporter.h's keys)
		std::string Id{};  // its handle, 16 hex digits: DeriveSubAssetHandle(source handle, Key)
		AssetType Type = AssetType::None;
	};

	// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 10): registry struct "PrefabRebuildDiagnostic", a diagnostic
	// of a rebuild of an open scene's prefab instances that a method caused (EditorContext's PrefabRebuildCollector), every
	// override the rebuild dropped (PREFAB_STALE_OVERRIDE) among them; asset.import, asset.reimport, asset.setImportSettings,
	// prefab.apply, prefab.revert, edit.undo and edit.redo report them as rebuildDiagnostics, also logged. Registered by
	// RegisterEditMethodTypes, the first of those domains to register its types.
	struct PrefabRebuildDiagnostic
	{
		std::string Scene{}; // the open scene's project path; empty for a scene never saved
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		std::string Code{};
		std::string Message{};
		std::string Pointer{}; // within the instance root's entity: /Components/Prefab/Overrides/<i> for a dropped override
		std::string Entity{};  // the instance root, 16 hex digits
	};

	struct AssetImportResult
	{
		AssetSummary Asset{};
		std::vector<AssetSummary> SubAssets{};
		// Project-relative, sorted (the .meta files included). A replace: the files it wrote (would write in a dry run).
		std::vector<std::string> CopiedFiles{};
		std::vector<AssetDiagnosticInfo> Diagnostics{};
		uint32_t UndoIndex = 0;
		// A replace (empty otherwise), each sorted by key: the sub-assets whose keys the new version still has (their handles
		// unchanged), those it adds, and those it no longer has.
		std::vector<AssetSubAssetInfo> KeptSubAssets{};
		std::vector<AssetSubAssetInfo> AddedSubAssets{};
		std::vector<AssetSubAssetInfo> RemovedSubAssets{};
		// A replace: the files the previous version referenced that the new one does not, left in place; project-relative,
		// sorted.
		std::vector<std::string> UnreferencedFiles{};
		// M35: the diagnostics of the rebuilds of the open scenes' prefab instances a replace of a prefab caused.
		std::vector<PrefabRebuildDiagnostic> RebuildDiagnostics{};
	};

	// asset.reimport {asset}: EditorAssetManager::ReimportAsync of a main asset, bypassing the cache; a pending operation.
	// Not undoable itself (derived data; a changed sub-asset list rewrites the .meta through the AssetWriter). When the asset
	// is a Prefab that an open scene instantiates or another prefab may nest (Docs/Decisions/0031-m20-contract.md decisions 8
	// and 15), the operation then, before it resolves, rewrites the prefabs nesting it from its new version
	// (EditorContext::CreateNestingPrefabUpdateCommand) and rebuilds the addressed scene's instances of them and of it
	// (CreatePrefabUpdateCommand), as an undo step of its own ("Update Prefab Instances"), and every other open scene's in
	// that scene's own history (EditorContext::PropagatePrefabUpdate). Not a scene-target method: it acts on every open scene.
	struct AssetReimportParams
	{
		std::string Asset{};
	};

	struct AssetReimportResult
	{
		AssetSummary Asset{};
		std::vector<AssetSummary> SubAssets{};
		std::vector<AssetDiagnosticInfo> Diagnostics{};
		std::vector<PrefabRebuildDiagnostic> RebuildDiagnostics{}; // M35: those of the prefab instances it rebuilt
	};

	// Registry enum "AssetCreateType" (§13.5 asset.create {type: Material|Scene|Prefab|SoundEffect|Folder|SpriteSheet|Tilemap|
	// StringTable|Heightfield|Foliage}).
	enum class AssetCreateType : uint8_t
	{
		Material,
		Scene,
		Prefab,
		SoundEffect, // M12: a .sfx sound effect (§6.6)
		Folder,
		SpriteSheet, // M18: a .spritesheet sprite sheet (§6.9; Docs/Decisions/0029-m18-contract.md decision 18)
		Tilemap,     // M21: a .tilemap tilemap (§6.9; Docs/Decisions/0032-m21-contract.md decision 23)
		StringTable, // M22: a .stringtable string table (§6; Docs/Decisions/0033-m22-contract.md decision 10)
		Heightfield, // M26: a .heightfield heightfield (§6, §6.8; Docs/Decisions/0037-m26-contract.md decision 20)
		Foliage      // M49: a .foliage instance set (§6.14; Docs/Decisions/0068-m49-scatter.md decision 3A)
	};

	// asset.create {type, path, values?}: creates a native asset at project-relative `path` (below Assets/, with the type's
	// extension: .material, .scene, .prefab, .sfx, .spritesheet, .stringtable) with its .meta, or a folder. `values` is a
	// partial object of registry PascalCase keys over the defaults: MaterialData's ("Material") for a Material, and, from
	// M12, the sound effect's ("SoundEffect", Audio/SoundSynth.h, written with SoundEffectToText) for a SoundEffect, which
	// must then pass ValidateSoundEffect (at least one layer; every violation Validation located under /values, such as
	// /values/Layers/0/Notes/2, as for a material); for the other types it must be absent. A Scene is an empty scene
	// named after the file stem; a Prefab holds one root entity named after the file stem. The new asset's id and type are
	// its importer's main type (a SoundEffect is an AudioClip, §7.4). One AssetEditCommand, which also creates the missing
	// parent folders; supports dry runs (the files then go to the overlay, §13.4). M17 friction F07 (additive): a Folder
	// whose path is already a directory succeeds without a command (nothing written, undoIndex 0) and reports created:
	// false, so an edit.batch no longer fails on a folder the project template made; a file at the path stays AlreadyExists.
	// M18 (additive; Docs/Decisions/0029-m18-contract.md decision 18): a SpriteSheet (.spritesheet) takes `values` of the
	// "SpriteSheet" registry struct (Asset/SpriteSheetData.h, written with SpriteSheetToText) over the defaults (no texture,
	// no frames, no clips; absent values make that empty sheet), which must pass ValidateSpriteSheet (every violation
	// Validation located under /values, such as /values/Clips/0/Frames/2/Frame); when its Texture is a registered Texture
	// that loads, every frame's Rect must also lie inside the texture (Validation at /values/Frames/<i>/Rect naming the
	// texture's size). Its type is SpriteSheet.
	// M21 (additive; Docs/Decisions/0032-m21-contract.md decision 23): a Tilemap (.tilemap) takes `values` of the "Tilemap"
	// registry struct (Asset/TilemapData.h, written with TilemapToText) over the defaults (unit cells in 16-cell chunks, no
	// palette, no chunks; absent values make that empty map), which must pass ValidateTilemap (every violation Validation
	// located under /values, such as /values/Chunks/0/Tiles/3). A palette entry's Sheet takes every asset reference of §7.1,
	// rewritten to the handle of the SpriteSheet it names (InvalidArgument at /values/Palette/<i>/Sheet for an asset of another
	// type); its frames are not checked against the sheet (project.validate's TILEMAP_FRAME_OUT_OF_RANGE). Its type is Tilemap.
	// M22 (additive; Docs/Decisions/0033-m22-contract.md decision 10): a StringTable (.stringtable) takes `values` of the
	// "StringTable" registry struct (Asset/StringTableData.h, written with StringTableToText) over the defaults (the locale
	// "en" and no entries; absent values make that empty table), which must pass ValidateStringTable (every violation
	// Validation located under /values, such as /values/Entries/1/Key). Its type is StringTable.
	// M26 (additive; Docs/Decisions/0037-m26-contract.md decision 20): a Heightfield (.heightfield) is a flat heightfield of
	// 129 x 129 samples at height 0 (MakeFlatHeightfield, written with WriteHeightfieldSource: a binary source, not JSON) and
	// takes no values; terrain.importHeightmap converts a heightmap instead, and terrain.edit sculpts it. Its type is
	// Heightfield.
	// M49 (additive; Docs/Decisions/0068-m49-scatter.md decision 3A): a Foliage (.foliage) is an empty instance set (no layer,
	// written with WriteFoliageSource: a binary source) and takes no values; foliage.edit places its instances. Its type is
	// Foliage.
	struct AssetCreateParams
	{
		AssetCreateType Type = AssetCreateType::Material;
		std::string Path{};
		VariantValue Values{};
	};

	struct AssetCreateResult
	{
		AssetSummary Asset{}; // empty id and type None for a Folder
		std::string Path{};   // project-relative
		uint32_t UndoIndex = 0;
		bool Created = false; // M17 friction F07: false only for a Folder whose path was already a directory
	};

	// asset.getProperties {asset}: the properties of a native asset (§13.5: materials; sound effects from M12, the .sfx
	// document's fields after its header; sprite sheets from M18, the .spritesheet document's fields after its header;
	// tilemaps from M21, the .tilemap document's fields after its header; string tables from M22, the .stringtable
	// document's fields after its header) as its registry JSON (PascalCase, every field).
	struct AssetGetPropertiesParams
	{
		std::string Asset{};
	};

	struct AssetGetPropertiesResult
	{
		AssetSummary Asset{};
		VariantValue Values{};
	};

	// asset.setProperties {asset, values}: an RFC 7386 merge patch of a native asset's properties (null resets a field),
	// validated through the registry and written as one AssetEditCommand; supports dry runs. A sprite sheet's result passes
	// asset.create's checks (ValidateSpriteSheet, and every frame inside its texture when the texture loads); an array in the
	// patch (Frames, Clips) replaces the whole array, as RFC 7386 says. A tilemap's result passes ValidateTilemap, its palette's
	// Sheets taking every asset reference as asset.create's do; its Palette and Chunks are replaced whole (painting cells is
	// tilemap.paint's). A string table's result passes asset.create's check (ValidateStringTable); its Locales and Entries are
	// arrays, each replaced whole. A material's change shows in a running play session's next rendered frame, whatever the
	// session (a material is presentation only, EditorAssetManager::IsPresentationOnly, so it neither changes the state hash
	// nor marks the session modified); a play session in lockstep (a recording or replay included) or a test run sees any
	// other native asset's change only after it ends: its reload is deferred like a script reload (§7.5 race rule 4).
	struct AssetSetPropertiesParams
	{
		std::string Asset{};
		VariantValue Values{}; // an object
	};

	struct AssetSetPropertiesResult
	{
		AssetSummary Asset{};
		VariantValue Values{}; // after the patch, every field
		uint32_t UndoIndex = 0;
	};

	// asset.getImportSettings {asset}: the import settings of a main asset's .meta (every field of its importer's settings
	// struct).
	struct AssetGetImportSettingsParams
	{
		std::string Asset{};
	};

	struct AssetGetImportSettingsResult
	{
		AssetSummary Asset{};
		std::string Importer{};
		VariantValue Settings{};
	};

	// asset.setImportSettings {asset, settings}: an RFC 7386 merge patch of the import settings, validated against the
	// importer's settings struct, written to the .meta as one AssetEditCommand; the asset reimports (asynchronously, like
	// any write: the result does not wait for the import). Exception, §5.5 "Update": when the asset is a Prefab (a glTF) that
	// an open scene instantiates or another prefab may nest (Docs/Decisions/0031-m20-contract.md decisions 8 and 15), the
	// reimport runs before the method returns and the AssetEditCommand is composed with the rewrite of the prefabs nesting
	// it (EditorContext::CreateNestingPrefabUpdateCommand) and EditorContext::CreatePrefabUpdateCommand into one undo step (a
	// CompositeCommand; Utils::UpdatePrefabVersion), so the nesting prefabs and the addressed scene's instances follow the
	// new settings (Scale, MergeMeshes) and one undo restores all of it; every other open scene's instances follow it, and
	// its undo and redo, in that scene's own history (EditorContext::PropagatePrefabUpdate).
	struct AssetSetImportSettingsParams
	{
		std::string Asset{};
		VariantValue Settings{}; // an object
	};

	struct AssetSetImportSettingsResult
	{
		AssetSummary Asset{};
		std::string Importer{};
		VariantValue Settings{}; // after the patch, every field
		uint32_t UndoIndex = 0;
		std::vector<PrefabRebuildDiagnostic> RebuildDiagnostics{}; // M35: those of the prefab instances it rebuilt
	};

	// asset.move {asset, path}: AssetMoveCommand of a main asset to project-relative `path` (below Assets/); the handle and
	// every reference survive (§7.3). Refused for an asset that another asset found by path (a standalone texture a glTF
	// reuses, EditorAssetManager::GetPathDependents), whose reference would break.
	struct AssetMoveParams
	{
		std::string Asset{};
		std::string Path{};
	};

	struct AssetMoveResult
	{
		AssetSummary Asset{};                  // with its new path
		std::vector<std::string> MovedFiles{}; // the new project-relative paths, the .meta files and dependencies included
		uint32_t UndoIndex = 0;
	};

	// asset.delete {asset}: AssetDeleteCommand of a main asset (to Library/Trash/, undoable; never a permanent delete). When
	// another asset found it by path (EditorAssetManager::GetPathDependents) the delete still runs and logs a warning naming
	// those assets, whose next import fails until it is restored. M16 friction S3-07 (additive): `asset` may also name a
	// folder below Assets/ (a project path) that holds no files, only empty folders: an AssetEditCommand removes it and them
	// (nothing to trash; undo creates them again), reported with an empty asset id, type None, no trash directory and
	// RemovedFolders. A folder that holds files is refused with Validation naming its first files. The folders are removed
	// without recursion (EditorContext::RemoveProjectFile), so a folder that also holds an entry the VFS cannot list (a host
	// name no VfsPath can spell) is refused with InvalidState and nothing is removed (FX-6 review).
	struct AssetDeleteParams
	{
		std::string Asset{};
	};

	struct AssetDeleteResult
	{
		AssetSummary Asset{};                    // as it was
		std::string TrashDirectory{};            // project-relative, "Library/Trash/<entry>"
		std::vector<std::string> TrashedFiles{}; // the old project-relative paths, the .meta files and dependencies included
		uint32_t UndoIndex = 0;
		std::vector<std::string> RemovedFolders{}; // a folder delete: the folder and the empty folders below it, sorted
	};

	namespace Automation {

		// asset.list. Errors: InvalidArgument for a dir outside Assets/ and engine://, a malformed engine path, one that names a
		// built-in asset, a limit outside 1 to 1000 or a malformed cursor; NotFound for a dir that does not exist (an engine://
		// folder no built-in lies below).
		[[nodiscard]] Result<AssetListResult> AssetList(EditorMethodContext& context, const AssetListParams& params);
		// asset.info. Errors: InvalidArgument for a malformed reference; NotFound for an unknown asset (with suggestions).
		[[nodiscard]] Result<AssetInfoResult> AssetInfo(EditorMethodContext& context, const AssetInfoParams& params);
		// asset.import. Errors (immediate): InvalidArgument for a destDir outside Assets/, a source without an importer, or a
		// settings value that is not an object; NotFound for a missing source; ImportFailed naming a rejected URI of the
		// closure; PermissionDenied for a symbolic link, a reparse point or a closure file outside the source's directory;
		// AlreadyExists when a destination file exists (its hint names replace: true); Unsupported for a dry run without
		// replace. With replace: NotFound at /destDir when no imported asset is at the destination; InvalidArgument at
		// /destDir for a dependency file there, and at /source when the new file's importer is not the asset's (a type
		// change); AlreadyExists at /source for a closure file whose bytes differ that is not this asset's dependency;
		// ImportFailed at /source when the new file does not import in the sandbox (nothing written); the sandbox's errors.
		// Errors (when the operation resolves): the import's, and for a replaced Prefab those of asset.reimport's update of
		// the prefabs nesting it and of its instances.
		[[nodiscard]] Result<Scope<PendingOperation>> AssetImport(EditorMethodContext& context, const AssetImportParams& params);
		// asset.reimport. Errors: as asset.info; InvalidArgument for a sub-asset, dependency or built-in; when the operation
		// resolves, the import's errors, and for a Prefab Validation PREFAB_CYCLE for a nesting cycle and those of the nesting
		// rewrite and of EditorContext::CreatePrefabUpdateCommand (the new version stays imported; nothing else changed).
		[[nodiscard]] Result<Scope<PendingOperation>> AssetReimport(EditorMethodContext& context, const AssetReimportParams& params);
		// asset.create. Errors: InvalidArgument for a path outside Assets/, a wrong extension, values given for a type that
		// takes none, a Material's, SoundEffect's, SpriteSheet's, Tilemap's or StringTable's values that are not an object or
		// that set "Format" or "Version", and a tilemap palette Sheet that names no SpriteSheet; NotFound for a Sheet reference
		// that names nothing; AlreadyExists (for a Folder, only when a file is at its path); Validation for invalid values
		// (located under /values; a SoundEffect without layers, a SpriteSheet frame outside its texture and a StringTable's
		// repeated key included).
		[[nodiscard]] Result<AssetCreateResult> AssetCreate(EditorMethodContext& context, const AssetCreateParams& params);
		// asset.getProperties. Errors: as asset.info; InvalidArgument for an asset that is not native (with the hint
		// "use asset.getImportSettings").
		[[nodiscard]] Result<AssetGetPropertiesResult> AssetGetProperties(EditorMethodContext& context, const AssetGetPropertiesParams& params);
		// asset.setProperties. Errors: as asset.getProperties; InvalidArgument for values that are not an object or that set
		// "Format" or "Version", and asset.create's for a tilemap palette's Sheet references; Validation (located under /values)
		// for an invalid result, a material's, a sound effect's, a sprite sheet's, a tilemap's or a string table's.
		[[nodiscard]] Result<AssetSetPropertiesResult> AssetSetProperties(EditorMethodContext& context, const AssetSetPropertiesParams& params);
		// asset.getImportSettings. Errors: as asset.info; InvalidArgument for a sub-asset or built-in.
		[[nodiscard]] Result<AssetGetImportSettingsResult> AssetGetImportSettings(EditorMethodContext& context,
			const AssetGetImportSettingsParams& params);
		// asset.setImportSettings. Errors: as asset.getImportSettings; InvalidArgument for settings that are not an object or
		// an importer without settings; Validation (located under /settings); for an instanced or nested Prefab, the import's
		// errors, Validation PREFAB_CYCLE for a nesting cycle (nothing written) and those of the nesting rewrite and
		// EditorContext::CreatePrefabUpdateCommand (nothing changed then).
		[[nodiscard]] Result<AssetSetImportSettingsResult> AssetSetImportSettings(EditorMethodContext& context,
			const AssetSetImportSettingsParams& params);
		// asset.move. Errors: as asset.info; those of AssetMoveCommand::Create (InvalidState naming the assets that found it by
		// path) and Execute.
		[[nodiscard]] Result<AssetMoveResult> AssetMove(EditorMethodContext& context, const AssetMoveParams& params);
		// asset.delete. Errors: as asset.info; those of AssetDeleteCommand::Create and Execute. A folder: InvalidArgument for
		// Assets/ itself, Validation for one that holds files, and the AssetEditCommand's errors (InvalidState for one that holds
		// an entry no project path can spell, nothing removed).
		[[nodiscard]] Result<AssetDeleteResult> AssetDelete(EditorMethodContext& context, const AssetDeleteParams& params);

	}

	// Registers AssetDiagnosticInfo, AssetSubAssetInfo, the enums AssetState and AssetCreateType, and the params and result
	// structs above.
	void RegisterAssetMethodTypes(TypeRegistry& registry);

	// Registers the eleven methods. Tools (§13.8): asset.list, asset.import, asset.create, asset.setProperties, asset.move,
	// asset.delete; the others through engine_call. Mutates: import, reimport, create, setProperties, setImportSettings, move,
	// delete. SupportsDryRun: create, setProperties and import (a replace only, resolved at once; MethodRegistry::AddPending,
	// §13.4). AllowedInBatch: list, info, getProperties, getImportSettings,
	// create, setProperties, setImportSettings, move and delete (every effect goes through EditorContext::Execute, so the
	// Tetris scaffold's batch of asset.create ops is atomic, §13.11); import and reimport are pending operations and are not.
	// None is available in the launcher state; asset.info and asset.list are not in the Runtime subset.
	void RegisterAssetMethods(MethodRegistry& methods);

}
