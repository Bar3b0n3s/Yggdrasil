#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Result.h"
#include "Engine/Reflection/VariantValue.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// File provenance (Architecture §13.4 "Provenance"). The demo audit (Scripts/AuditProvenance.py, M16) proves from this
// file and the transcript (TranscriptLog.h), both committed, that every engine-consumed file of a game project was written
// by the editor through automation.
//
// Automation/Provenance.json, frozen by the M4 contract (ADR 0008 decision 10), canonical JsonWriter (tabs, LF), entries
// sorted by Path (byte-wise), one per path:
//     {
//         "Format": "Provenance", "Version": 1,
//         "Entries": [
//             { "Path": "Assets/Scenes/Main.scene", "XXH64": "<16 lowercase hex digits of the file's bytes>",
//               "Method": "scene.save", "RequestId": 17, "Client": "engine-mcp", "TranscriptLine": 42 }
//         ]
//     }
// "RequestId" is the JSON-RPC id as sent (an integer or a string), null for "ui" writes only; "TranscriptLine" is the
// request's 1-based line in Automation/BuildLog.jsonl, null when the request carried none. "Method" is the automation method,
// "ui" for writes by the windowed UI (the audit rejects those for demo projects). A "cli" entry carries its own request's
// id and transcript line: Editor --upgrade's batch transcribes its requests project.refreshAssets (id 1) and
// project.upgrade (id 2) and attributes their writes to them (Docs/Decisions/0026-m16-contract.md decisions 11 and 13).
// Dry runs and read-only editors never record.

namespace Engine {

	class VirtualFileSystem;

	// Who wrote a file: the request being served (set per request by the AutomationServer, EditorContext::SetWriteAttribution),
	// or the UI when no request is being served.
	struct WriteAttribution
	{
		std::string Method = "ui";
		VariantValue RequestId{};                 // the JSON-RPC id; null for "ui" only (a "cli" request has its own id)
		std::string Client = "ui";                // session.hello client.name, "batch", "cli", "test" or "ui"
		std::optional<uint64_t> TranscriptLine{}; // params._meta.transcriptLine
	};

	// One recorded file.
	struct ProvenanceEntry
	{
		std::string Path{}; // project-relative, '/' separators
		uint64_t Hash = 0;  // XXH64 (seed 0) of the bytes written
		std::string Method{};
		VariantValue RequestId{};
		std::string Client{};
		std::optional<uint64_t> TranscriptLine{};
	};

	// The in-memory provenance of one open project, saved after every recorded write. Owned by EditorContext while a writable
	// project is open. Main thread only. A value type.
	class ProvenanceRecorder
	{
	public:
		static constexpr std::string_view FormatName = "Provenance";
		static constexpr uint32_t CurrentVersion = 1;
		// Project-relative.
		static constexpr std::string_view FilePath = "Automation/Provenance.json";

		// How Save retries a write that the platform refused with PermissionDenied (Docs/Decisions/0085-phase-12-setup.md
		// decision 1 (a)). On Windows another process that holds the file open without sharing deletion (Python's open(), an
		// indexer, a scanner) makes the rename that replaces it fail (Engine/Platform/PublishedFile.h); such a reader holds
		// it for a moment. So Save makes up to SaveAttempts attempts and waits SaveRetryWaits[n - 1] after the n-th refused
		// one: 750 ms of waiting in all, which bounds a failure only; a save that succeeds never depends on it. Any
		// PermissionDenied is retried, but only a reader's refusal ends by itself: a read-only file keeps refusing, and so
		// does an EACCES or EPERM on Linux and macOS, where no reader blocks a rename. Any other error fails at once.
		static constexpr uint32_t SaveAttempts = 5;
		static constexpr std::array<std::chrono::milliseconds, SaveAttempts - 1> SaveRetryWaits = { std::chrono::milliseconds(50),
			std::chrono::milliseconds(100), std::chrono::milliseconds(200), std::chrono::milliseconds(400) };

		// What Save does between two attempts, given the wait: Save(vfs) sleeps for it; a test passes its own, which ends the
		// refusal instead, so no outcome depends on timing.
		using SaveWait = std::function<void(std::chrono::milliseconds wait)>;

		// Whether writes to `path` (project-relative) are recorded: a ".eproj" file at the project root, the root ".luaurc"
		// (the type checker reads it; Docs/Decisions/0026-m16-contract.md decision 13, G5), every file under "Assets/"
		// (§13.4) and every file under "Native/", the game's native module (Docs/Decisions/0030-m19-contract.md decision 35).
		// Library/ (the module's builds included), Automation/ and anything else are not.
		[[nodiscard]] static bool IsRecordedPath(std::string_view path);

		// Reads project://Automation/Provenance.json; a missing file gives an empty recorder. Errors: Parse (line and column)
		// or Validation (located) for a malformed file, UnsupportedVersion for a newer one; the VFS read errors.
		[[nodiscard]] static Result<ProvenanceRecorder> Load(const VirtualFileSystem& vfs);

		// The canonical document of `entries` (sorted by Path, asserted) and its inverse. FromText errors: Parse; Validation
		// for a wrong header, a mistyped member, an XXH64 that is not 16 hex digits, unsorted or duplicate paths.
		[[nodiscard]] static std::string ToText(std::span<const ProvenanceEntry> entries);
		[[nodiscard]] static Result<std::vector<ProvenanceEntry>> FromText(std::string_view text);

		// Records that `path` (asserted IsRecordedPath) now holds bytes with `hash`, written by `attribution`, replacing the
		// path's previous entry.
		void Record(std::string_view path, uint64_t hash, const WriteAttribution& attribution);

		// Whether the project-relative `path` is `root` or a path below it.
		[[nodiscard]] static bool IsAtOrBelow(std::string_view path, std::string_view root);

		// Forgets the entry of `path` (project-relative), when there is one: the editor moved or removed the file
		// (EditorContext::MoveProjectFile, RemoveProjectFile), so no entry names a file that no longer exists (§13.12 rule 3).
		// Returns whether an entry was removed.
		bool Remove(std::string_view path);

		// Puts `entry` back exactly as it was, attribution included, replacing the entry of its path: EditorContext's write
		// path, when it undoes a change whose record could not be saved (Docs/Decisions/0085-phase-12-setup.md decision 1).
		void Restore(ProvenanceEntry entry);

		// Writes ToText(GetEntries()) atomically to project://Automation/Provenance.json (creating Automation/), retrying a
		// refused write as SaveAttempts describes and sleeping between the attempts. This write is not itself recorded.
		// Errors: the VFS write errors; PermissionDenied, with a hint, when every attempt was refused.
		[[nodiscard]] Status Save(VirtualFileSystem& vfs) const;

		// Save, calling `wait` (not empty, asserted) between two attempts instead of sleeping.
		[[nodiscard]] Status Save(VirtualFileSystem& vfs, const SaveWait& wait) const;

		// Save with one attempt and no retry: EditorContext's saves after the asset manager's own writes once a save has
		// already failed, whose entries wait in memory for the next save anyway, so a refusal that lasts never holds up each
		// of them (decision 1 (d)). Errors: as Save's.
		[[nodiscard]] Status SaveOnce(VirtualFileSystem& vfs) const;

		// Every entry, sorted by Path.
		[[nodiscard]] std::span<const ProvenanceEntry> GetEntries() const { return m_Entries; }
		// The entry of `path`, or nullptr.
		[[nodiscard]] const ProvenanceEntry* Find(std::string_view path) const;
		// The entries at `root` or below it (a file's path, or a folder's), in path order.
		[[nodiscard]] std::vector<ProvenanceEntry> FindAtOrBelow(std::string_view root) const;
	private:
		std::vector<ProvenanceEntry> m_Entries;
	};

}
