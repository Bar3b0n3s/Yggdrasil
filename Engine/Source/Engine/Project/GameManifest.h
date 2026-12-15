#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Project/ProjectSettings.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The exported game's manifest, Game.json (Architecture §14.1, §14.3), frozen by the M7 contract
// (Docs/Decisions/0012-m7-decisions.md decision 10). The exporter writes it next to the executable (EditorCore/Export); the
// Runtime reads it before anything else, because its Name is the application name (the user-data folder of logs, crash
// reports and user://, §4.4) and its Window and Simulation set up the process.
//
//     { "Format": "GameManifest", "Version": 3, "Name": "Tetris", "EngineVersion": "0.1.0",
//       "Build": "0.1.0+3f2a9c1d4e5b", "GameVersion": "1.2.0", "Label": "demo", "StartScene": "8a61c0d2e4f31b77",
//       "Paks": [ { "Path": "Data/Engine.pak", "XXH64": "<16 hex>" }, { "Path": "Data/Game.pak", "XXH64": "<16 hex>" } ],
//       "Window": { "Title": "Tetris", "Width": 720, "Height": 900, "VSync": true, "Fullscreen": false, "Resizable": true },
//       "Simulation": { "FixedHz": 60, "MaxStepsPerFrame": 5, "Seed": 1, "MaxEntities": 65536 },
//       "Testing": false }
//
// Keys in this order, written by the canonical JsonWriter (Pretty, LF, tabs; §6). Window and Simulation are the project's
// WindowSettings and SimulationSettings with every field (Window's Resizable included, as §14.1's example shows) and
// the project loader's rules. Paths are relative to the manifest's directory, forward slashes, VfsPath rules (no "..", no
// absolute paths, no reserved names); Paks holds exactly two entries, Engine.pak then Game.pak (§14.1). Hashes and the
// start scene are 16 lowercase hex digits (§4.8: never JSON numbers). "Testing": true admits the M13 Runtime's
// --feature-test runner over cooked suites and replays. Both boolean values round-trip; the exporter writes true for a
// testing export (ExportSpecification::Testing, M15; Docs/Decisions/0024-m15-contract.md decision 6). The flag does not
// expose automation or a source compiler in Dist.
//
// Version 2 (M19, Docs/Decisions/0030-m19-contract.md decision 18, B-BVER; GameManifestBuildVersion, reserved by the
// phase 1 ledger) adds "Build" after "EngineVersion": the exporting build's id as FormatBuildId writes it
// ("0.14.0+3f2a9c1d4e5b.dirty", Core/BuildId.h), which ParseBuildId must read back and whose version must equal
// EngineVersion. The readers accept versions 1 and 2: a version 1 manifest has no Build (one is an unknown key there) and
// reads with an empty Build.
//
// Version 3 (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3H; GameManifestGameVersionVersion,
// phase 14's ledger) adds "GameVersion" and "Label" after "Build": the project's Export.Version at the export, three decimal
// parts of 0 to 65535 without signs or leading zeros (ParseVersionTriple, Core/VersionText.h), and the export's build label,
// empty or 1 to MaxBuildLabelBytes letters, digits, '-' and '.' (IsBuildLabel). The readers accept versions 1 to 3: versions 1
// and 2 read with an empty GameVersion and Label (either is an unknown key there); SaveToString always writes version 3 and
// needs a valid Build, GameVersion and Label.

namespace Engine {

	// The first manifest version with Build (decision 18).
	inline constexpr uint32_t GameManifestBuildVersion = 2;
	// M71: the first manifest version with GameVersion and Label, GameManifest::CurrentVersion.
	inline constexpr uint32_t GameManifestGameVersionVersion = 3;

	// One pak the game mounts, with the XXH64 (seed 0) of its whole file.
	struct GameManifestPak
	{
		std::string Path{};
		uint64_t Hash = 0;

		bool operator==(const GameManifestPak&) const = default;
	};

	struct GameManifest
	{
		static constexpr std::string_view FormatName = "GameManifest";
		static constexpr uint32_t CurrentVersion = GameManifestGameVersionVersion;
		// The manifest's file name next to the executable (§14.1).
		static constexpr std::string_view FileName = "Game.json";

		std::string Name{};          // the project's Name: non-empty, a valid file name (the executable's and the user-data folder's)
		std::string EngineVersion{}; // the exporting engine's version (EngineVersionString)
		// Version 2 (decision 18): the exporting build's id, FormatBuildId(GetBuildId()); empty when read from version 1.
		std::string Build{};
		// Version 3 (M71): the project's Export.Version at the export, and the export's build label (empty for none); both
		// empty when read from versions 1 and 2.
		std::string GameVersion{};
		std::string Label{};
		UUID StartScene{}; // the Scene asset the game starts with (in Game.pak)
		std::vector<GameManifestPak> Paks{};
		WindowSettings Window{};
		SimulationSettings Simulation{};
		bool Testing = false;
	};

	// Reads and writes Game.json (see the file comment). Static functions only; pure apart from the file reads; thread-safe.
	// They need no EngineContext: the Runtime reads the manifest in its ApplicationFactory, before the ProcessContext exists,
	// so they never log (errors are values).
	class GameManifestSerializer
	{
	public:
		// The canonical text, always the current version. Errors: Validation for a manifest that LoadFromString would reject
		// (located at its JSON pointer), so a written manifest always reads back equal: an empty or invalid Build, or one
		// whose version differs from EngineVersion, is Validation at /Build (decision 18); a GameVersion that is no version,
		// at /GameVersion, and a Label that is no build label, at /Label (M71).
		[[nodiscard]] static Result<std::string> SaveToString(const GameManifest& manifest);

		// Reads a manifest strictly: unknown keys, wrong types and out-of-range values are Validation errors located at their
		// JSON pointer ("/Simulation/FixedHz"); a wrong Format, a Version below 1, an empty or invalid Name, an invalid
		// StartScene, a Paks array that does not hold exactly two entries (located at /Paks), an invalid pak path or hash, and
		// in version 2 a missing, empty or invalid Build or one of another version than EngineVersion (located at /Build),
		// and in version 3 a missing or invalid GameVersion or Label (located at /GameVersion, /Label), are Validation
		// errors; Testing accepts only a boolean (both true and false); a newer Version is UnsupportedVersion naming both
		// versions; invalid JSON is Parse (line and column).
		[[nodiscard]] static Result<GameManifest> LoadFromString(std::string_view text);

		// Reads `path` (a native path; UTF-8 validated) and LoadFromString. Errors: NotFound naming the path when the file is
		// missing (the Runtime exits 3, §4.1, "test_runtime_missing_manifest_exits_3"); Io; those of LoadFromString with the
		// path as the location's file.
		[[nodiscard]] static Result<GameManifest> LoadFromFile(const std::filesystem::path& path);
	};

	// The user-data root of a --feature-test run of a testing export without an explicit root (§14.3; ADR 0024 decision 6):
	// "<export>/bin/TestUserData", where <export> is the directory of `manifestPath` (an absolute Game.json path), or, for
	// the manifest of a macOS bundle (".../<Name>.app/Contents/Resources/Game.json"), the directory that holds the .app, so
	// a test run never writes into the signed bundle. ProcessContext appends the manifest's Name. Pure (no file access).
	[[nodiscard]] std::filesystem::path GetTestingUserDataRoot(const std::filesystem::path& manifestPath);

}
