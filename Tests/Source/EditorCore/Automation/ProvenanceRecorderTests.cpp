#include "TestsPCH.h"

#include "EditorCore/Automation/ProvenanceRecorder.h"

#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Mounts/MemoryMount.h"
#include "Engine/Core/Mounts/NativeDirectoryMount.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Support/PlatformProbes.h"
#include "Support/RefusingFileMount.h"
#include "Support/TempDirectory.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <string>
#include <vector>

namespace Engine {

	static WriteAttribution MakeAttribution(std::string method, Json requestId, std::string client, std::optional<uint64_t> line)
	{
		WriteAttribution attribution;
		attribution.Method = std::move(method);
		attribution.RequestId = VariantValue(std::move(requestId));
		attribution.Client = std::move(client);
		attribution.TranscriptLine = line;
		return attribution;
	}

	static Scope<VirtualFileSystem> MakeProvenanceVfs()
	{
		Scope<VirtualFileSystem> vfs = CreateScope<VirtualFileSystem>();
		REQUIRE(vfs->Mount("project", CreateScope<MemoryMount>()).has_value());
		return vfs;
	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("ProvenanceRecorder: entries are sorted by path, one per path, and written canonically")
		{
			Scope<VirtualFileSystem> vfs = MakeProvenanceVfs();
			Result<ProvenanceRecorder> recorder = ProvenanceRecorder::Load(*vfs);
			REQUIRE(recorder.has_value());
			CHECK(recorder->GetEntries().empty());

			recorder->Record("Assets/Scripts/Game.luau", 0x0123456789abcdefull, MakeAttribution("script.write", Json(3), "engine-mcp", 9));
			recorder->Record("Tetris.eproj", 0x1111ull, MakeAttribution("project.create", Json(1), "engine-mcp", 2));
			recorder->Record("Assets/Scenes/Main.scene", 0x2222ull, MakeAttribution("scene.new", Json("r-5"), "engine-mcp", 5));
			recorder->Record("Assets/Scripts/Game.luau", 0x3333ull, MakeAttribution("script.write", Json(4), "engine-mcp", 11));
			REQUIRE(recorder->GetEntries().size() == 3);
			CHECK(recorder->GetEntries()[0].Path == "Assets/Scenes/Main.scene");
			CHECK(recorder->GetEntries()[1].Path == "Assets/Scripts/Game.luau");
			CHECK(recorder->GetEntries()[1].Hash == 0x3333ull);
			CHECK(recorder->GetEntries()[1].TranscriptLine == 11u);
			CHECK(recorder->GetEntries()[2].Path == "Tetris.eproj");

			REQUIRE(recorder->Save(*vfs).has_value());
			const Result<VfsPath> file = VfsPath::Parse("project://Automation/Provenance.json");
			REQUIRE(file.has_value());
			const Result<std::string> text = vfs->ReadText(*file);
			REQUIRE(text.has_value());
			CHECK(*text == ProvenanceRecorder::ToText(recorder->GetEntries()));
			CHECK(text->starts_with("{\n\t\"Format\": \"Provenance\",\n\t\"Version\": 1,"));
			CHECK(text->contains("\"XXH64\": \"0000000000003333\""));
			CHECK(text->contains("\"RequestId\": \"r-5\""));

			const Result<ProvenanceRecorder> reloaded = ProvenanceRecorder::Load(*vfs);
			REQUIRE(reloaded.has_value());
			REQUIRE(reloaded->GetEntries().size() == 3);
			const ProvenanceEntry* scene = reloaded->Find("Assets/Scenes/Main.scene");
			REQUIRE(scene != nullptr);
			CHECK(scene->RequestId.Get() == Json("r-5"));
			const ProvenanceEntry* project = reloaded->Find("Tetris.eproj");
			REQUIRE(project != nullptr);
			CHECK(project->Method == "project.create");
		}

		// Docs/Decisions/0026-m16-contract.md decision 13 (G6): only "ui" writes have null ids and lines; a "cli" entry carries
		// its own request's id and transcript line (EditorAppTests' --upgrade cases).
		TEST_CASE("ProvenanceRecorder: ui writes have null request ids and transcript lines")
		{
			std::vector<ProvenanceEntry> entries = { { .Path = "Assets/A.scene", .Hash = 1, .Method = "ui", .RequestId = {}, .Client = "ui", .TranscriptLine = std::nullopt } };
			const std::string text = ProvenanceRecorder::ToText(entries);
			CHECK(text.contains("\"RequestId\": null"));
			CHECK(text.contains("\"TranscriptLine\": null"));
			const Result<std::vector<ProvenanceEntry>> read = ProvenanceRecorder::FromText(text);
			REQUIRE(read.has_value());
			CHECK((*read)[0].RequestId.IsNull());
			CHECK_FALSE((*read)[0].TranscriptLine.has_value());
		}

		TEST_CASE("ProvenanceRecorder: only the .eproj at the root and files under Assets/ are recorded")
		{
			CHECK(ProvenanceRecorder::IsRecordedPath("Tetris.eproj"));
			CHECK(ProvenanceRecorder::IsRecordedPath("Assets/Scenes/Main.scene"));
			CHECK(ProvenanceRecorder::IsRecordedPath("Assets/Scenes/Main.scene.meta"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("Library/Cache/x.bin"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("Automation/Provenance.json"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("Sub/Other.eproj"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("AGENTS.md"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("AssetsX/a.scene"));
		}

		// Docs/Decisions/0026-m16-contract.md decision 13 (G5): the type checker reads the root .luaurc, so it is engine-consumed
		// and recorded like the .eproj (project.create records it; ProjectMethodsTests), and a hand edit fails the audit.
		TEST_CASE("ProvenanceRecorder: a root .luaurc is a recorded path")
		{
			CHECK(ProvenanceRecorder::IsRecordedPath(".luaurc"));
			CHECK(ProvenanceRecorder::IsRecordedPath("Assets/Scripts/.luaurc"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("Sub/.luaurc"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath(".luaurc.bak"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("x.luaurc"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath(".gitignore"));

			ProvenanceRecorder recorder;
			recorder.Record(".luaurc", 7, MakeAttribution("project.create", Json(1), "engine-mcp", 1));
			recorder.Record("Game.eproj", 8, MakeAttribution("project.create", Json(1), "engine-mcp", 1));
			REQUIRE(recorder.GetEntries().size() == 2);
			CHECK(recorder.GetEntries()[0].Path == ".luaurc");
			const Result<std::vector<ProvenanceEntry>> read = ProvenanceRecorder::FromText(ProvenanceRecorder::ToText(recorder.GetEntries()));
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			REQUIRE(read->size() == 2);
			CHECK((*read)[0].Path == ".luaurc");
		}

		// Docs/Decisions/0030-m19-contract.md decision 35: a game's native module is engine-consumed, so every file below Native/
		// is recorded like a file below Assets/ ("the provenance audit covers the module's sources"); its builds below
		// Library/Native/ are not.
		TEST_CASE("ProvenanceRecorder: files below Native/ are recorded and the module's builds are not")
		{
			CHECK(ProvenanceRecorder::IsRecordedPath("Native/Spinner.cpp"));
			CHECK(ProvenanceRecorder::IsRecordedPath("Native/Systems/Move.h"));
			CHECK(ProvenanceRecorder::IsRecordedPath("Native/Notes.txt"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("Native"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("Native/"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("NativeX/Spinner.cpp"));
			CHECK_FALSE(ProvenanceRecorder::IsRecordedPath("Library/Native/Builds/00000001/NativeBuild.json"));
		}

		TEST_CASE("ProvenanceRecorder: malformed files are located errors")
		{
			CHECK(ProvenanceRecorder::FromText("{").error().GetCode() == ErrorCode::Parse);
			CHECK(ProvenanceRecorder::FromText(R"({"Format":"Scene","Version":1,"Entries":[]})").error().GetCode() == ErrorCode::Validation);
			CHECK(ProvenanceRecorder::FromText(R"({"Format":"Provenance","Version":2,"Entries":[]})").error().GetCode() == ErrorCode::UnsupportedVersion);
			const Result<std::vector<ProvenanceEntry>> unsorted = ProvenanceRecorder::FromText(
				R"({"Format":"Provenance","Version":1,"Entries":[
				{"Path":"b","XXH64":"0000000000000001","Method":"ui","RequestId":null,"Client":"ui","TranscriptLine":null},
				{"Path":"a","XXH64":"0000000000000001","Method":"ui","RequestId":null,"Client":"ui","TranscriptLine":null}]})");
			REQUIRE_FALSE(unsorted.has_value());
			CHECK(unsorted.error().GetCode() == ErrorCode::Validation);
			const Result<std::vector<ProvenanceEntry>> badHash = ProvenanceRecorder::FromText(
				R"({"Format":"Provenance","Version":1,"Entries":[
				{"Path":"a","XXH64":"12","Method":"ui","RequestId":null,"Client":"ui","TranscriptLine":null}]})");
			REQUIRE_FALSE(badHash.has_value());
			CHECK(badHash.error().GetLocation().JsonPointer == "/Entries/0/XXH64");
			const Result<std::vector<ProvenanceEntry>> unknown = ProvenanceRecorder::FromText(
				R"({"Format":"Provenance","Version":1,"Entries":[
				{"Path":"a","XXH64":"0000000000000001","Method":"ui","RequestId":null,"Client":"ui","TranscriptLine":null,"Extra":1}]})");
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetLocation().JsonPointer == "/Entries/0/Extra");
			const Result<std::vector<ProvenanceEntry>> badLine = ProvenanceRecorder::FromText(
				R"({"Format":"Provenance","Version":1,"Entries":[
				{"Path":"a","XXH64":"0000000000000001","Method":"ui","RequestId":null,"Client":"ui","TranscriptLine":0}]})");
			REQUIRE_FALSE(badLine.has_value());
			CHECK(badLine.error().GetLocation().JsonPointer == "/Entries/0/TranscriptLine");
		}

		TEST_CASE("ProvenanceRecorder: a malformed provenance file fails to load with its path")
		{
			Scope<VirtualFileSystem> vfs = MakeProvenanceVfs();
			const Result<VfsPath> directory = VfsPath::Parse("project://Automation");
			REQUIRE(directory.has_value());
			REQUIRE(vfs->CreateDirectories(*directory).has_value());
			const Result<VfsPath> file = VfsPath::Parse("project://Automation/Provenance.json");
			REQUIRE(file.has_value());
			const std::string text = R"({"Format":"Provenance","Version":1,"Entries":7})";
			REQUIRE(vfs->WriteFileAtomic(*file, std::as_bytes(std::span(text.data(), text.size()))).has_value());

			const Result<ProvenanceRecorder> loaded = ProvenanceRecorder::Load(*vfs);
			REQUIRE_FALSE(loaded.has_value());
			CHECK(loaded.error().GetCode() == ErrorCode::Validation);
			CHECK(loaded.error().GetLocation().File == "Automation/Provenance.json");
			CHECK(loaded.error().GetLocation().JsonPointer == "/Entries");
		}

		TEST_CASE("ProvenanceRecorder: recording a path again replaces its entry and Find misses unknown paths")
		{
			ProvenanceRecorder recorder;
			recorder.Record("Game.eproj", 1, MakeAttribution("project.create", Json(1), "engine-mcp", 1));
			recorder.Record("Game.eproj", 2, MakeAttribution("project.setSettings", Json("abc"), "engine-mcp", std::nullopt));
			REQUIRE(recorder.GetEntries().size() == 1);
			const ProvenanceEntry* entry = recorder.Find("Game.eproj");
			REQUIRE(entry != nullptr);
			CHECK(entry->Hash == 2);
			CHECK(entry->Method == "project.setSettings");
			CHECK(entry->RequestId.Get() == Json("abc"));
			CHECK_FALSE(entry->TranscriptLine.has_value());
			CHECK(recorder.Find("Other.eproj") == nullptr);
		}

		TEST_CASE("ProvenanceRecorder: Remove forgets an entry and keeps the others sorted")
		{
			Scope<VirtualFileSystem> vfs = MakeProvenanceVfs();
			Result<ProvenanceRecorder> recorder = ProvenanceRecorder::Load(*vfs);
			REQUIRE(recorder.has_value());
			recorder->Record("Assets/A.material", 1, MakeAttribution("asset.create", Json(1), "engine-mcp", 1));
			recorder->Record("Assets/B.material", 2, MakeAttribution("asset.create", Json(2), "engine-mcp", 2));
			CHECK(recorder->Remove("Assets/A.material"));
			CHECK_FALSE(recorder->Remove("Assets/A.material"));
			REQUIRE(recorder->GetEntries().size() == 1);
			CHECK(recorder->GetEntries().front().Path == "Assets/B.material");
		}

		// Docs/Decisions/0085-phase-12-setup.md decision 1 (b): a write path call that undoes its change puts the entries back.
		TEST_CASE("ProvenanceRecorder: Restore puts an entry back as it was, in path order")
		{
			ProvenanceRecorder recorder;
			recorder.Record("Assets/B.material", 2, MakeAttribution("asset.create", Json(2), "engine-mcp", 2));
			const ProvenanceEntry kept = { .Path = "Assets/A.material", .Hash = 1, .Method = "scene.save", .RequestId = VariantValue(Json("r-1")), .Client = "engine-mcp", .TranscriptLine = 7 };
			recorder.Restore(kept);
			recorder.Restore({ .Path = "Assets/B.material", .Hash = 3, .Method = "ui", .RequestId = {}, .Client = "ui", .TranscriptLine = std::nullopt });
			REQUIRE(recorder.GetEntries().size() == 2);
			const ProvenanceEntry& restored = recorder.GetEntries()[0];
			CHECK(restored.Path == "Assets/A.material");
			CHECK(restored.Hash == 1);
			CHECK(restored.Method == "scene.save");
			CHECK(restored.RequestId.Get() == Json("r-1"));
			CHECK(restored.TranscriptLine == 7u);
			const ProvenanceEntry& replaced = recorder.GetEntries()[1];
			CHECK(replaced.Hash == 3);
			CHECK(replaced.Method == "ui");
			CHECK(replaced.RequestId.IsNull());
		}

		// The review of the p12s-prov slot, finding 1: the entries a rename taken back puts back are those at its path or below.
		TEST_CASE("ProvenanceRecorder: FindAtOrBelow finds a path and every path below it, never a sibling that shares its prefix")
		{
			ProvenanceRecorder recorder;
			for (const std::string_view path : { "Assets/Red.material", "Assets/Red.material.meta", "Assets/Red/Deep.material", "Assets/Redder.material" })
				recorder.Record(path, 1, MakeAttribution("asset.create", Json(1), "engine-mcp", 1));
			const auto paths = [&recorder](std::string_view root)
			{
				std::vector<std::string> found;
				for (const ProvenanceEntry& entry : recorder.FindAtOrBelow(root))
					found.push_back(entry.Path);
				return found;
			};
			CHECK(paths("Assets/Red.material") == std::vector<std::string>{ "Assets/Red.material" });
			CHECK(paths("Assets/Red") == std::vector<std::string>{ "Assets/Red/Deep.material" });
			CHECK(paths("Assets").size() == 4);
			CHECK(paths("Assets/Blue.material").empty());
			CHECK(ProvenanceRecorder::IsAtOrBelow("Assets/Red/Deep.material", "Assets/Red"));
			CHECK_FALSE(ProvenanceRecorder::IsAtOrBelow("Assets/Redder.material", "Assets/Red"));
		}

		// Docs/Decisions/0085-phase-12-setup.md decision 1 (a). The stand-in mount refuses the record's file while told to, and
		// the wait Save calls between its attempts is where a refusal ends, so no outcome depends on timing.
		TEST_CASE("ProvenanceRecorder: a refused save is retried within its bound, and any other failure fails at once")
		{
			Scope<VirtualFileSystem> vfs = MakeProvenanceVfs();
			Test::RefusingFileMount& refusing = Test::InstallRefusingFileMount(*vfs, "project", std::string(ProvenanceRecorder::FilePath), ErrorCode::PermissionDenied);
			const Result<VfsPath> file = VfsPath::Parse("project://Automation/Provenance.json");
			REQUIRE(file.has_value());
			ProvenanceRecorder recorder;
			recorder.Record("Assets/A.scene", 1, MakeAttribution("scene.save", Json(1), "engine-mcp", 1));

			// Refused twice, then accepted: the first two waits of the bound, and the record is written.
			std::vector<std::chrono::milliseconds> waits;
			const Status retried = recorder.Save(*vfs, [&waits, &refusing](std::chrono::milliseconds wait)
			{
				waits.push_back(wait);
				refusing.SetRefusing(waits.size() < 2);
			});
			REQUIRE_MESSAGE(retried.has_value(), retried.error().ToString());
			CHECK(refusing.GetRefusals() == 2);
			CHECK(waits == std::vector<std::chrono::milliseconds>{ ProvenanceRecorder::SaveRetryWaits[0], ProvenanceRecorder::SaveRetryWaits[1] });
			CHECK(vfs->ReadText(*file).value_or("") == ProvenanceRecorder::ToText(recorder.GetEntries()));

			// Refused at every attempt: SaveAttempts attempts with every wait between them, then the refusal, with the file as
			// it was.
			const std::string saved = ProvenanceRecorder::ToText(recorder.GetEntries());
			recorder.Record("Assets/B.scene", 2, MakeAttribution("scene.save", Json(2), "engine-mcp", 2));
			refusing.SetRefusing(true);
			waits.clear();
			const Status exhausted = recorder.Save(*vfs, [&waits](std::chrono::milliseconds wait)
			{
				waits.push_back(wait);
			});
			REQUIRE_FALSE(exhausted.has_value());
			CHECK(exhausted.error().GetCode() == ErrorCode::PermissionDenied);
			CHECK_FALSE(exhausted.error().GetHint().empty());
			CHECK(refusing.GetRefusals() == 2 + ProvenanceRecorder::SaveAttempts);
			CHECK(waits == std::vector<std::chrono::milliseconds>(ProvenanceRecorder::SaveRetryWaits.begin(), ProvenanceRecorder::SaveRetryWaits.end()));
			CHECK(vfs->ReadText(*file).value_or("") == saved);

			// SaveOnce makes one attempt only, refused or not (the review of the p12s-prov slot, finding 2).
			const Status once = recorder.SaveOnce(*vfs);
			REQUIRE_FALSE(once.has_value());
			CHECK(once.error().GetCode() == ErrorCode::PermissionDenied);
			CHECK_FALSE(once.error().GetHint().empty());
			CHECK(refusing.GetRefusals() == 3 + ProvenanceRecorder::SaveAttempts);
			refusing.SetRefusing(false);
			REQUIRE(recorder.SaveOnce(*vfs).has_value());
			CHECK(vfs->ReadText(*file).value_or("") == ProvenanceRecorder::ToText(recorder.GetEntries()));

			// Any other failure, such as a full disk's, is not retried.
			Scope<VirtualFileSystem> full = MakeProvenanceVfs();
			Test::RefusingFileMount& failing = Test::InstallRefusingFileMount(*full, "project", std::string(ProvenanceRecorder::FilePath), ErrorCode::Io);
			waits.clear();
			const Status failed = recorder.Save(*full, [&waits](std::chrono::milliseconds wait)
			{
				waits.push_back(wait);
			});
			REQUIRE_FALSE(failed.has_value());
			CHECK(failed.error().GetCode() == ErrorCode::Io);
			CHECK(failing.GetRefusals() == 1);
			CHECK(waits.empty());
		}

#if defined(ENGINE_PLATFORM_WINDOWS)
		// Skerries' S20: another process read Provenance.json for a moment as the editor saved it. A reader that does not share
		// deletion (Python's open()) makes the rename that replaces the file fail; the wait between the attempts is where this
		// reader lets go.
		TEST_CASE("ProvenanceRecorder: a save refused for a moment by a reader is retried and succeeds")
		{
			const Test::TempDirectory directory("ProvenanceReader");
			VirtualFileSystem vfs;
			Result<Scope<NativeDirectoryMount>> mount = NativeDirectoryMount::Create(directory.GetPath());
			REQUIRE_MESSAGE(mount.has_value(), mount.error().ToString());
			REQUIRE(vfs.Mount("project", std::move(*mount)).has_value());
			ProvenanceRecorder recorder;
			recorder.Record("Assets/A.scene", 1, MakeAttribution("scene.save", Json(1), "engine-mcp", 1));
			REQUIRE(recorder.Save(vfs).has_value());

			Result<Test::HeldFileHandle> reader = Test::OpenForReadingWithoutSharingDeletion(directory / ProvenanceRecorder::FilePath);
			REQUIRE_MESSAGE(reader.has_value(), reader.error().ToString());
			recorder.Record("Assets/B.scene", 2, MakeAttribution("scene.save", Json(2), "engine-mcp", 2));
			std::vector<std::chrono::milliseconds> waits;
			const Status saved = recorder.Save(vfs, [&waits, &reader](std::chrono::milliseconds wait)
			{
				waits.push_back(wait);
				reader->reset();
			});
			REQUIRE_MESSAGE(saved.has_value(), saved.error().ToString());
			CHECK(waits == std::vector<std::chrono::milliseconds>{ ProvenanceRecorder::SaveRetryWaits[0] });
			CHECK(FileSystem::ReadText(directory / ProvenanceRecorder::FilePath).value_or("") == ProvenanceRecorder::ToText(recorder.GetEntries()));
		}
#endif
	}

}
