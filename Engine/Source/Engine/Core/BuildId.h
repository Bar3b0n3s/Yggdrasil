#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"

#include <string>
#include <string_view>

// The build id (Docs/Decisions/0030-m19-contract.md decision 13, B-BVER): which engine build made a file or answers a
// session. Before M19 the engine reported the constant EngineVersionString everywhere; the build id adds the commit the
// binary was built from and whether its working tree had uncommitted changes, so an exported game, a session file or a
// session.hello names the exact build.
//
// Where it appears (decision 13): session.hello's and session.info's "build", the automation session files' "build"
// (§13.2), Engine.pak's metadata "Build" and GameManifest v2's "Build" (Game.json), each as FormatBuildId's text. Replay
// headers record EngineVersionString (ADR 0038, friction F10; Asset/ReplayData.h), never the build id, so a commit
// rewrites no replay; the state hash never sees either (§9.1).

namespace Engine {

	// The engine's semantic version (MAJOR.MINOR.PATCH): session.hello's, session.info's and the session files'
	// "engineVersion" (§13.2), the EngineVersion of exported manifests and Engine.pak's metadata, and from ADR 0038
	// (friction F10) the EngineVersion of a new recording's replay header. It moved here from
	// Automation/Protocol/JsonRpc.h, which includes this header, with the build id. The backlog program's reservation
	// ledgers (Docs/Decisions/0028-backlog-program.md) own its value: the last lander of each phase bumps the minor
	// version (0.2.0 at the end of phase 1, 0.3.0, 0.4.0, 0.5.0, 0.6.0, 0.7.0, 0.8.0, 0.9.0, 0.10.0, 0.11.0, 0.12.0,
	// 0.13.0, 0.14.0 and 0.15.0 after phases 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 and 14), so parallel milestone branches never take the same value. 0.2.0 since M20, phase 1's last lander
	// (Docs/Decisions/0031-m20-contract.md decision 10), 0.3.0 since M23, phase 2's (Docs/Decisions/0034-m23-contract.md
	// decision 17), 0.4.0 since M26, phase 3's (Docs/Decisions/0037-m26-contract.md decision 19), 0.5.0 since M27, phase 4's
	// (Docs/Decisions/0038-m27-rolling-ball.md decision 13), 0.6.0 since phase 5's second batch landing, whose last
	// landers were M30 and M33 (Docs/Decisions/0042-world-tree-engine-program.md, the ledger's EngineVersionString row),
	// 0.7.0 since phase 6's landing of M36 to M40 (Docs/Decisions/0052-world-tree-phase-6.md, the ledger's
	// EngineVersionString row), 0.8.0 since phase 7's landing of M41 and M42 (Docs/Decisions/0058-m41-bone-attachments.md,
	// its amendment for M42 and the ledger's EngineVersionString row), 0.9.0 since phase 8's landing of M43 to M48, whose
	// last lander was M48 (Docs/Decisions/0060-skerries-engine-program.md, the ledger's EngineVersionString row), 0.10.0
	// since phase 9's landing of M49 to M53, whose last lander was M52 (ADR 0060's phase 9 ledger, the EngineVersionString
	// row; Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 7), 0.11.0 since phase 10's landing of M54
	// to M58, whose last lander was M54 (ADR 0060's phase 10 ledger, the EngineVersionString row;
	// Docs/Decisions/0074-m54-terrain-for-islands.md decision 7), 0.12.0 since phase 11's landing of M59 to M63, whose
	// last lander was M61 (ADR 0060's phase 11 ledger, the EngineVersionString row; Docs/Decisions/0082-m61-weather.md
	// decision 7), 0.13.0 since phase 12's landing of M64 and M65, whose last lander was M65 (ADR 0060's phase 12
	// ledger, the EngineVersionString row; Docs/Decisions/0087-m65-island-streaming.md decision 7), 0.14.0 since phase
	// 13's landing of M67 and M66, whose last lander was M66 (Docs/Decisions/0088-phase-13.md, the ledger's
	// EngineVersionString row; Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 7), and 0.15.0 since phase 14's
	// landing of M73, M72, M71, M68, M69 and M70, whose last lander was M70 (Docs/Decisions/0091-updraft-ninth-bell-engine-
	// program.md, the phase 14 ledger's EngineVersionString row; Docs/Decisions/0094-m70-ropes.md decision 7).
	// Since a new recording records it, a bump changes FeatureTest's scaffold-recorded replays, which Scaffold.py --check
	// compares byte for byte: the bumping commit regenerates FeatureTest (Scaffold.py, then Scaffold.py --check). The
	// committed demos' replays keep the version they were recorded with, which no verification and no state hash reads.
	inline constexpr std::string_view EngineVersionString = "0.15.0";

	// The build a binary is, stamped when it was built (decision 13).
	struct BuildId
	{
		// EngineVersionString of the build.
		std::string Version{};
		// The commit the build's working tree had checked out: exactly 12 lowercase hex digits (the abbreviation is fixed, so
		// a later commit never lengthens it); empty when the build had no git repository or git was unavailable.
		std::string Commit{};
		// True when tracked files of that working tree differed from Commit (staged or not), or when a file git neither
		// tracks nor ignores lay below a directory the engine, editor and Runtime are built from (Engine/, Editor/, Runtime/,
		// Resources/), since premake compiles every source there, added or not, and the build copies the resources; so a
		// new source not yet added marks the build dirty. Always false without a Commit.
		bool Dirty = false;

		[[nodiscard]] bool operator==(const BuildId& other) const = default;
	};

	// This binary's build id: Version is EngineVersionString; Commit and Dirty are the values Scripts/Build.py stamped into
	// the build (decision 13's stamp), or empty and false for a build that has no stamp (a build outside Build.py, such as
	// the IDE's, without an earlier stamp). Thread-safe; the same value for the whole process.
	[[nodiscard]] const BuildId& GetBuildId();

	// The build id as one string, semantic-versioning build metadata: "<Version>" without a commit, "<Version>+<Commit>"
	// for a clean tree, "<Version>+<Commit>.dirty" for a dirty one ("0.15.0+3f2a9c1d4e5b.dirty"). Asserts a valid id (a
	// Version of three decimal numbers without leading zeros, a Commit of 12 lowercase hex digits or empty, Dirty only with
	// a Commit).
	[[nodiscard]] std::string FormatBuildId(const BuildId& id);

	// Parses FormatBuildId's text back. Errors: InvalidArgument naming the text for anything else (a version that is not
	// three decimal numbers without signs or leading zeros, a commit that is not 12 lowercase hex digits, a suffix other
	// than ".dirty", other build metadata, a pre-release part).
	[[nodiscard]] Result<BuildId> ParseBuildId(std::string_view text);

}
