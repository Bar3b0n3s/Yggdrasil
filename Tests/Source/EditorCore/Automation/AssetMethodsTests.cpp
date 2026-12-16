#include "TestsPCH.h"

#include "EditorCore/Automation/AssetMethods.h"

#include "EditorCore/EditorContext.h"
#include "EditorCore/Project/ProjectManager.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FontData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Asset/TilemapData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/AssetPipeline/Importers/FontImporter.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/AssetTestFixture.h"
#include "Support/AutomationTestClient.h"
#include "Support/ExpectLog.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Engine {

	namespace {

		Json ParseAssetMethodJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		Json CallOrFail(Test::AutomationFixture& setup, std::string_view method, const Json& params)
		{
			Result<Json> result = setup.Call(method, params);
			INFO(std::string(method));
			REQUIRE_MESSAGE(result.has_value(), result.error().ToString());
			return std::move(*result);
		}

		// Writes Tests/Data/Assets/Gltf/<file> to project://Assets/Models/<file> through the editor's write path.
		void WriteGltfFixture(Test::AutomationFixture& setup, std::string_view file)
		{
			Result<Buffer> bytes = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Gltf/" + std::string(file)));
			REQUIRE_MESSAGE(bytes.has_value(), bytes.error().ToString());
			const VfsPath path = VfsPath::Create("project", "Assets/Models/" + std::string(file)).value_or(VfsPath());
			REQUIRE(setup.GetEditor().CreateProjectDirectory(path.GetParent()).has_value());
			REQUIRE(setup.GetEditor().WriteProjectFile(path, *bytes).has_value());
		}

		// The scene's /Room: an entity holding an instance of Assets/Models/Hierarchy.gltf, saved as Assets/Prefabs/Room.prefab
		// and replaced by an instance of it, so the glTF's instance is nested in the room's and Room.prefab nests the glTF
		// (Docs/Decisions/0031-m20-contract.md decision 8). Returns Room.prefab's file.
		std::filesystem::path CreateRoomNestingHierarchy(Test::AutomationFixture& setup)
		{
			WriteGltfFixture(setup, "Hierarchy.gltf");
			CallOrFail(setup, "project.refreshAssets", Json::object());
			CallOrFail(setup, "entity.create", Json{ { "name", "Room" } });
			CallOrFail(setup, "prefab.instantiate", Json{ { "prefab", "Assets/Models/Hierarchy.gltf" }, { "parent", "/Room" } });
			CallOrFail(setup, "prefab.create", Json{ { "entity", "/Room" }, { "path", "Assets/Prefabs/Room.prefab" }, { "replaceWithInstance", true } });
			return setup.GetEditorFixture().GetProjectRoot() / "Assets/Prefabs/Room.prefab";
		}

		// The height of the glTF's Base node in the room `room` (its Transform's Translation y; Hierarchy.gltf places it at 1).
		float ReadBaseHeight(Test::AutomationFixture& setup, std::string_view room)
		{
			const Json base = CallOrFail(setup, "entity.get", Json{ { "entity", std::format("{}/Hierarchy/Base", room) }, { "components", Json::array({ "Transform" }) } });
			return JsonReader(base["entity"]["components"]["Transform"]["Translation"][1]).ReadFloat().value_or(-1.0f);
		}

		// Tests/Data/Assets/Gltf/Replace/<version>/<file>, a native path: the two versions of Kit.gltf that World Tree brief 08's
		// asset.import {replace: true} swaps (MakeGltfFixtures.py).
		std::string ReplaceFixture(std::string_view version, std::string_view file = "Kit.gltf")
		{
			return (Test::GetTestDataPath("Assets/Gltf/Replace") / std::string(version) / std::string(file)).generic_string();
		}

		// asset.import's params for Replace/<version>/Kit.gltf into Assets/Kit, with replace when asked.
		Json ImportKit(std::string_view version, bool replace)
		{
			Json params{ { "source", ReplaceFixture(version) }, { "destDir", "Assets/Kit" } };
			if (replace)
				params["replace"] = true;
			return params;
		}

		// The bytes of the project file `path` (project-relative); empty when it cannot be read.
		Buffer ReadProjectBytes(Test::AutomationFixture& setup, std::string_view path)
		{
			return FileSystem::ReadFile(setup.GetEditor().GetProject().GetProjectFile().parent_path() / FileSystem::PathFromUtf8(path)).value_or(Buffer());
		}

		// The bytes of Tests/Data/Assets/Gltf/Replace/<version>/<file>.
		Buffer ReadReplaceFixture(std::string_view version, std::string_view file)
		{
			Result<Buffer> bytes = FileSystem::ReadFile(FileSystem::PathFromUtf8(ReplaceFixture(version, file)));
			REQUIRE_MESSAGE(bytes.has_value(), bytes.error().ToString());
			return std::move(*bytes);
		}

		// Whether the project file `path` (project-relative) exists.
		bool ProjectFileExists(Test::AutomationFixture& setup, std::string_view path)
		{
			return setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", std::string(path)).value_or(VfsPath()));
		}

		// The handles of the sub-assets of `asset` by key, as asset.info lists them.
		std::map<std::string, std::string> ReadSubAssetIds(Test::AutomationFixture& setup, std::string_view asset)
		{
			const Json info = CallOrFail(setup, "asset.info", Json{ { "asset", asset } });
			std::map<std::string, std::string> ids;
			for (const Json& subAsset : info["subAssets"])
			{
				const std::string path = JsonReader(subAsset["path"]).ReadString().value_or(std::string());
				ids[path.substr(path.find('#') + 1)] = JsonReader(subAsset["id"]).ReadString().value_or(std::string());
			}
			return ids;
		}

		// The components value of a MeshRenderer that draws the built-in cube with `materials`, asset references.
		Json MeshRendererWithMaterials(Json materials)
		{
			return Json{ { "MeshRenderer", Json{ { "Mesh", "engine://Meshes/Cube" }, { "Materials", std::move(materials) } } } };
		}

		// One op of edit.batch's ops.
		Json BatchOp(std::string_view method, Json params)
		{
			return Json{ { "method", std::string(method) }, { "params", std::move(params) } };
		}

		// The keys of a replace's sub-asset list (keptSubAssets, addedSubAssets or removedSubAssets), in order.
		std::vector<std::string> ReadKeys(const Json& list)
		{
			std::vector<std::string> keys;
			for (const Json& entry : list)
				keys.push_back(JsonReader(entry["key"]).ReadString().value_or(std::string()));
			return keys;
		}

		// The key and id of each entry of a replace's sub-asset list.
		std::map<std::string, std::string> ReadKeyIds(const Json& list)
		{
			std::map<std::string, std::string> ids;
			for (const Json& entry : list)
				ids[JsonReader(entry["key"]).ReadString().value_or(std::string())] = JsonReader(entry["id"]).ReadString().value_or(std::string());
			return ids;
		}

	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("AssetMethods: asset.create, setProperties, move and delete are undoable steps")
		{
			Test::AutomationFixture setup("AssetCreateSetMoveDelete");
			Json created = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "material", "path": "Assets/Materials/Red.material",
				"values": {"BaseColor": [0.9, 0.15, 0.15, 1], "Roughness": 0.45}})"));
			CHECK(created["asset"]["type"] == Json("Material"));
			CHECK(created["asset"]["path"] == Json("Assets/Materials/Red.material"));
			const std::string id = JsonReader(created["asset"]["id"]).ReadString().value_or(std::string());
			REQUIRE(id.size() == 16);
			CHECK(created["undoIndex"] != Json(0));

			Json properties = CallOrFail(setup, "asset.getProperties", Json{ { "asset", id } });
			CHECK(properties["values"]["Roughness"] == Json(0.45f));
			Json set = CallOrFail(setup, "asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Materials/Red.material", "values": {"Metallic": 1}})"));
			CHECK(set["values"]["Metallic"] == Json(1.0f));
			CHECK(set["values"]["Roughness"] == Json(0.45f));

			Json moved = CallOrFail(setup, "asset.move", Json{ { "asset", id }, { "path", "Assets/Red.material" } });
			CHECK(moved["asset"]["id"] == Json(id));
			CHECK(moved["asset"]["path"] == Json("Assets/Red.material"));
			Json deleted = CallOrFail(setup, "asset.delete", Json{ { "asset", id } });
			CHECK(deleted["trashDirectory"] == Json("Library/Trash/" + id));
			CHECK_FALSE(setup.Call("asset.info", Json{ { "asset", id } }).has_value());

			// Undo the delete, the move and the edit: the file is back with its first content and its handle.
			REQUIRE(setup.Call("edit.undo", Json{ { "steps", 3 } }).has_value());
			Json info = CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Materials/Red.material" } });
			CHECK(info["asset"]["id"] == Json(id));
			CHECK(CallOrFail(setup, "asset.getProperties", Json{ { "asset", id } })["values"]["Metallic"] == Json(0.0f));
		}

		// M16 friction S3-07: asset.delete knew only assets, so the folder a trashed recording left behind could not be removed
		// ("NotFound: no asset 'Assets/Tests/Probe'"). An empty folder is now removed as one undoable command, and a folder
		// that holds files is refused, naming them.
		TEST_CASE("AssetMethods: asset.delete removes an empty folder as one undoable command and refuses a folder that holds files")
		{
			Test::AutomationFixture setup("AssetDeleteFolder");
			const VirtualFileSystem& vfs = setup.GetEditor().GetVfs();
			const auto exists = [&vfs](std::string_view path)
			{
				return vfs.Exists(VfsPath::Create("project", std::string(path)).value_or(VfsPath()));
			};
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Folder", "path": "Assets/Probe/Inner"})"));
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Full/Red.material"})"));

			Json refused = setup.Request("asset.delete", Json{ { "asset", "Assets/Full" } });
			REQUIRE_MESSAGE(refused.contains("error"), refused.dump());
			CHECK(refused["error"]["data"]["errorCode"] == Json("Validation"));
			const std::string detail = refused["error"]["data"]["issues"][0]["message"].dump();
			CHECK(detail.find("not empty") != std::string::npos);
			CHECK(detail.find("Assets/Full/Red.material") != std::string::npos);
			CHECK(detail.find("Assets/Full/Red.material.meta") != std::string::npos);
			CHECK(refused["error"]["data"]["issues"][0]["pointer"] == Json("/asset"));
			CHECK(refused["error"]["data"]["issues"][0]["hint"].dump().find("delete its assets first") != std::string::npos);
			CHECK(exists("Assets/Full/Red.material"));

			Json deleted = CallOrFail(setup, "asset.delete", Json{ { "asset", "Assets/Probe" } });
			CHECK(deleted["asset"] == Json{ { "id", "" }, { "path", "Assets/Probe" }, { "type", "None" } });
			CHECK(deleted["removedFolders"] == Json::array({ "Assets/Probe", "Assets/Probe/Inner" }));
			CHECK(deleted["trashDirectory"] == Json(""));
			CHECK(deleted["trashedFiles"] == Json::array());
			CHECK(deleted["undoIndex"] != Json(0));
			CHECK_FALSE(exists("Assets/Probe"));
			REQUIRE(setup.Call("edit.undo", Json::object()).has_value());
			CHECK(exists("Assets/Probe/Inner"));
			REQUIRE(setup.Call("edit.redo", Json::object()).has_value());
			CHECK_FALSE(exists("Assets/Probe"));

			// S3's case: the folder an asset leaves behind once the asset went to the trash.
			CallOrFail(setup, "asset.delete", Json{ { "asset", "Assets/Full/Red.material" } });
			CHECK(CallOrFail(setup, "asset.delete", Json{ { "asset", "project://Assets/Full" } })["removedFolders"] == Json::array({ "Assets/Full" }));
			CHECK_FALSE(exists("Assets/Full"));

			Json root = setup.Request("asset.delete", Json{ { "asset", "Assets" } });
			CHECK(root["error"]["data"]["errorCode"] == Json("InvalidArgument"));
			CHECK(exists("Assets"));
			Json missing = setup.Request("asset.delete", Json{ { "asset", "Assets/Nothing" } });
			CHECK(missing["error"]["data"]["errorCode"] == Json("NotFound"));
		}

		// FX-6 review: the folder form judged emptiness from VFS listings, which leave out host names no VfsPath can spell, and
		// the removal was recursive, so such a file was deleted for good with its "empty" folder. Folders are now removed
		// without recursion: the host refuses one that still holds anything, the command restores what it removed, and the
		// file survives.
		TEST_CASE("AssetMethods: asset.delete refuses a folder holding a file no project path can spell and deletes nothing")
		{
			Test::AutomationFixture setup("AssetDeleteHiddenFile");
			const VirtualFileSystem& vfs = setup.GetEditor().GetVfs();
			const auto exists = [&vfs](std::string_view path)
			{
				return vfs.Exists(VfsPath::Create("project", std::string(path)).value_or(VfsPath()));
			};
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Folder", "path": "Assets/Probe/Inner"})"));

			// "nul.txt" is a Windows reserved device name, which VfsPath rejects on every host, so no listing shows it. POSIX
			// hosts create it like any other name; Windows needs the extended-length form, which never resolves it to the device.
			const std::filesystem::path folder = setup.GetEditor().GetProject().GetProjectFile().parent_path() / "Assets" / "Probe";
#if defined(ENGINE_PLATFORM_WINDOWS)
			std::error_code error;
			const std::filesystem::path absolute = std::filesystem::absolute(folder / "nul.txt", error).lexically_normal();
			REQUIRE_FALSE(error);
			const std::filesystem::path hidden(L"\\\\?\\" + absolute.native());
#else
			const std::filesystem::path hidden = folder / "nul.txt";
#endif
			REQUIRE(FileSystem::WriteFileAtomic(hidden, AsBytes("notes"), { .KeepBackup = false }).has_value());
			const Result<std::vector<VfsEntry>> listed = vfs.List(VfsPath::Create("project", "Assets/Probe").value_or(VfsPath()), true);
			REQUIRE(listed.has_value());
			REQUIRE(listed->size() == 1);
			CHECK((*listed)[0].Path.GetPath() == "Assets/Probe/Inner");

			Json refused = setup.Request("asset.delete", Json{ { "asset", "Assets/Probe" } });
			REQUIRE_MESSAGE(refused.contains("error"), refused.dump());
			CHECK(refused["error"]["data"]["errorCode"] == Json("InvalidState"));
			const std::string detail = refused.dump();
			CHECK(detail.find("cannot list") != std::string::npos);
			CHECK(detail.find("nothing was removed") != std::string::npos);
			CHECK(FileSystem::ReadText(hidden) == std::string("notes"));
			CHECK(exists("Assets/Probe/Inner")); // removed first, then restored when the folder above it was refused

			// Once the file is gone the folder is empty for the host too.
			REQUIRE(FileSystem::Remove(hidden).has_value());
			CHECK(CallOrFail(setup, "asset.delete", Json{ { "asset", "Assets/Probe" } })["removedFolders"] == Json::array({ "Assets/Probe", "Assets/Probe/Inner" }));
			CHECK_FALSE(exists("Assets/Probe"));
		}

		TEST_CASE("AssetMethods: asset.create supports dry runs and rejects bad paths and values")
		{
			Test::AutomationFixture setup("AssetCreateDryRun");
			Json dry = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Dry.material", "dryRun": true})"));
			CHECK(dry["dryRun"] == Json(true));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Dry.material").value_or(VfsPath())));

			Json outside = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Library/Red.material"})"));
			CHECK(outside["error"]["code"] == Json(-32602));
			Json wrongExtension = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Red.mat"})"));
			CHECK(wrongExtension["error"]["code"] == Json(-32602));
			Json invalid = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Red.material", "values": {"Roughness": 2}})"));
			CHECK(invalid["error"]["data"]["issues"][0]["pointer"] == Json("/values/Roughness"));
			// An existing folder: "asset.create of an existing folder succeeds without a command and a file in the way is still
			// refused" below.
			Json folder = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Folder", "path": "Assets/Levels/Desert"})"));
			CHECK(folder["asset"]["id"] == Json(""));
			CHECK(folder["path"] == Json("Assets/Levels/Desert"));
			CHECK(folder["created"] == Json(true));
			const Result<FileInfo> created = setup.GetEditor().GetVfs().GetInfo(VfsPath::Create("project", "Assets/Levels/Desert").value_or(VfsPath()));
			REQUIRE(created.has_value());
			CHECK(created->IsDirectory);
		}

		// M25's friction F08 (Docs/Decisions/0036-m25-tetris-pixel-art.md) documents that a Scene, a Prefab and a Folder take no
		// values (asset.create's description, its values field and the prefab page): each refuses them at /values and writes
		// nothing, while null values are the same as none (the milestone review).
		TEST_CASE("AssetMethods: asset.create refuses values for a Scene, a Prefab and a Folder and writes nothing")
		{
			Test::AutomationFixture setup("AssetCreateNoValues");
			const VirtualFileSystem& vfs = setup.GetEditor().GetVfs();
			const size_t undoCount = setup.GetEditor().GetHistory().GetUndoCount();
			const std::vector<std::pair<std::string, std::string>> cases = { { "Scene", "Assets/Scenes/Level.scene" }, { "Prefab", "Assets/Prefabs/Cell.prefab" },
				{ "Folder", "Assets/Levels" } };
			for (const auto& [type, path] : cases)
			{
				CAPTURE(type);
				const Json refused = setup.Request("asset.create", Json{ { "type", type }, { "path", path }, { "values", Json{ { "X", 1 } } } });
				REQUIRE(refused.contains("error"));
				CHECK(refused["error"]["code"] == Json(-32602));
				CHECK(refused["error"]["data"]["issues"][0]["pointer"] == Json("/values"));
				CHECK_FALSE(vfs.Exists(VfsPath::Create("project", path).value_or(VfsPath())));
			}
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == undoCount);

			// Without values, or with null ones, each is created.
			CHECK(CallOrFail(setup, "asset.create", Json{ { "type", "Prefab" }, { "path", "Assets/Prefabs/Cell.prefab" }, { "values", nullptr } })["path"]
				== Json("Assets/Prefabs/Cell.prefab"));
			CHECK(CallOrFail(setup, "asset.create", Json{ { "type", "Scene" }, { "path", "Assets/Scenes/Level.scene" } })["path"] == Json("Assets/Scenes/Level.scene"));
			CHECK(vfs.Exists(VfsPath::Create("project", "Assets/Prefabs/Cell.prefab").value_or(VfsPath())));
		}

		// M26 (Docs/Decisions/0037-m26-contract.md decision 20; ADR 0028's amendment "M25's milestone review"): a Heightfield joins
		// the types that take no values, refused as the case above refuses a Scene's, a Prefab's and a Folder's.
		TEST_CASE("AssetMethods: asset.create refuses values for a Heightfield as for a Scene, a Prefab and a Folder, and writes nothing")
		{
			Test::AutomationFixture setup("AssetCreateHeightfieldNoValues");
			const VirtualFileSystem& vfs = setup.GetEditor().GetVfs();
			const size_t undoCount = setup.GetEditor().GetHistory().GetUndoCount();
			const std::string path = "Assets/Terrain/Ground.heightfield";
			const Json refused = setup.Request("asset.create", Json{ { "type", "Heightfield" }, { "path", path }, { "values", Json{ { "Resolution", 33 } } } });
			REQUIRE(refused.contains("error"));
			CHECK(refused["error"]["code"] == Json(-32602));
			CHECK(refused["error"]["data"]["issues"][0]["pointer"] == Json("/values"));
			CHECK_FALSE(vfs.Exists(VfsPath::Create("project", path).value_or(VfsPath())));
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == undoCount);

			// With null values, it is created.
			CHECK(CallOrFail(setup, "asset.create", Json{ { "type", "Heightfield" }, { "path", path }, { "values", nullptr } })["path"] == Json(path));
			CHECK(vfs.Exists(VfsPath::Create("project", path).value_or(VfsPath())));
		}

		// M17 friction F07: new projects already have the template's folders (ProjectManager), so asset.create {type: Folder}
		// of Assets/Materials failed with AlreadyExists and rolled back the whole edit.batch it was the first op of. A folder
		// that is already there now succeeds without a command (created: false); a file at the path is still refused.
		TEST_CASE("AssetMethods: asset.create of an existing folder succeeds without a command and a file in the way is still refused")
		{
			Test::AutomationFixture setup("AssetCreateExistingFolder");
			const VirtualFileSystem& vfs = setup.GetEditor().GetVfs();
			const auto exists = [&vfs](std::string_view path)
			{
				return vfs.Exists(VfsPath::Create("project", std::string(path)).value_or(VfsPath()));
			};
			const size_t undoCount = setup.GetEditor().GetHistory().GetUndoCount();
			for (const std::string_view folder : { "Assets/Materials", "Assets/Tests", "project://Assets/Audio" })
			{
				CAPTURE(folder);
				const Json existing = CallOrFail(setup, "asset.create", Json{ { "type", "Folder" }, { "path", folder } });
				CHECK(existing["created"] == Json(false));
				CHECK(existing["undoIndex"] == Json(0));
				CHECK(existing["asset"] == Json{ { "id", "" }, { "path", "" }, { "type", "None" } });
			}
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == undoCount);

			// A new folder is one undo step; asking for it again changes nothing.
			const Json created = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Folder", "path": "Assets/Levels/Desert"})"));
			CHECK(created["created"] == Json(true));
			CHECK(created["undoIndex"] != Json(0));
			const Json again = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Folder", "path": "Assets/Levels/Desert"})"));
			CHECK(again["created"] == Json(false));
			CHECK(again["undoIndex"] == Json(0));
			CHECK(again["path"] == Json("Assets/Levels/Desert"));
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == undoCount + 1);

			// A file at the path is still AlreadyExists, and stays a file.
			const Json material = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Red.material"})"));
			CHECK(material["created"] == Json(true));
			const Json file = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Folder", "path": "Assets/Red.material"})"));
			REQUIRE_MESSAGE(file.contains("error"), file.dump());
			CHECK(file["error"]["data"]["errorCode"] == Json("AlreadyExists"));
			CHECK(file["error"]["data"]["issues"][0]["pointer"] == Json("/path"));
			const Result<FileInfo> info = vfs.GetInfo(VfsPath::Create("project", "Assets/Red.material").value_or(VfsPath()));
			REQUIRE(info.has_value());
			CHECK_FALSE(info->IsDirectory);

			// S1's batch: a template folder first, then an asset in it, now runs as one undo step.
			const Json batch = CallOrFail(setup, "edit.batch", ParseAssetMethodJson(R"({"label": "Materials", "ops": [
				{"method": "asset.create", "params": {"type": "Folder", "path": "Assets/Materials"}},
				{"method": "asset.create", "params": {"type": "Material", "path": "Assets/Materials/Blue.material"}}]})"));
			CHECK(batch["results"][0]["created"] == Json(false));
			CHECK(batch["results"][1]["created"] == Json(true));
			CHECK(exists("Assets/Materials/Blue.material"));
			REQUIRE(setup.Call("edit.undo", Json::object()).has_value());
			CHECK_FALSE(exists("Assets/Materials/Blue.material"));
			CHECK(exists("Assets/Materials"));
		}

		// M17 friction F02: asset.list refused every dir outside the project, so a builder could find a built-in asset only
		// by guessing its path (engine://Environments/Studio). engine:// and the folders below it now list the built-in
		// catalogue (Resources/EngineAssets.json) as project assets are listed.
		TEST_CASE("AssetMethods: asset.list lists the built-in assets under engine://")
		{
			Test::AutomationFixture setup("AssetListBuiltins", true, std::nullopt, true);
			const BuiltinAssetCatalog& builtins = setup.GetEditor().GetAssets().GetBuiltins();
			REQUIRE(builtins.FindByPath("engine://Environments/Studio") != nullptr);

			const Json all = CallOrFail(setup, "asset.list", Json{ { "dir", "engine://" }, { "limit", 1000 } });
			CHECK(all["total"] == Json(builtins.GetEntries().size()));
			CHECK(all["nextCursor"] == Json(""));
			REQUIRE(all["assets"].size() == builtins.GetEntries().size());
			std::vector<std::string> paths;
			for (const Json& asset : all["assets"])
			{
				const std::string path = JsonReader(asset).ReadMember<std::string>("path").value_or(std::string());
				CAPTURE(path);
				const BuiltinAssetEntry* entry = builtins.FindByPath(path);
				REQUIRE(entry != nullptr);
				CHECK(asset == Json{ { "id", entry->Handle.ToString() }, { "path", entry->Path }, { "type", std::string(AssetTypeToString(entry->Type)) } });
				paths.push_back(path);
			}
			CHECK(std::ranges::is_sorted(paths));

			const Json environments = CallOrFail(setup, "asset.list", Json{ { "dir", "engine://Environments" } });
			CHECK(environments["assets"] == ParseAssetMethodJson(R"([{"id": "0000000000000202", "path": "engine://Environments/Sky", "type": "Environment"},
				{"id": "0000000000000201", "path": "engine://Environments/Studio", "type": "Environment"}])"));

			// type, recursive, limit and cursor work as for project assets.
			CHECK(CallOrFail(setup, "asset.list", Json{ { "dir", "engine://" }, { "type", "mesh" }, { "recursive", false } })["total"] == Json(0));
			const Json first = CallOrFail(setup, "asset.list", Json{ { "dir", "engine://" }, { "type", "Mesh" }, { "limit", 4 } });
			CHECK(first["total"] == Json(8));
			CHECK(first["assets"].size() == 4);
			CHECK(first["assets"][0]["path"] == Json("engine://Meshes/Capsule"));
			const Json rest = CallOrFail(setup, "asset.list", Json{ { "dir", "engine://Meshes" }, { "limit", 4 }, { "cursor", first["nextCursor"] } });
			CHECK(rest["assets"].size() == 4);
			CHECK(rest["assets"][2]["path"] == Json("engine://Meshes/RopeTube"));
			CHECK(rest["assets"][3]["path"] == Json("engine://Meshes/Sphere"));
			CHECK(rest["nextCursor"] == Json(""));

			// A folder no built-in lies below, a built-in asset, a malformed engine path and every other scheme are refused.
			CHECK(setup.Request("asset.list", Json{ { "dir", "engine://Nothing" } })["error"]["code"] == Json(-32001));
			CHECK(setup.Request("asset.list", Json{ { "dir", "engine://Meshes/Cube" } })["error"]["code"] == Json(-32602));
			CHECK(setup.Request("asset.list", Json{ { "dir", "engine://Meshes/" } })["error"]["code"] == Json(-32602));
			CHECK(setup.Request("asset.list", Json{ { "dir", "user://Replays" } })["error"]["code"] == Json(-32602));
			CHECK(setup.Request("asset.list", Json{ { "dir", "enginecache://" } })["error"]["code"] == Json(-32602));
		}

		// M17 friction F02: an unknown engine path was compared with the project's paths, so asset.info
		// {asset: "engine://Environments/Default"} got only "asset.list lists the project's assets". It now suggests the
		// closest built-in paths, in method params and component values alike.
		TEST_CASE("AssetMethods: an unknown engine path suggests the built-in assets it resembles")
		{
			Test::AutomationFixture setup("AssetBuiltinSuggestions", true, std::nullopt, true);
			const Json unknown = setup.Request("asset.info", Json{ { "asset", "engine://Environments/Default" } });
			REQUIRE_MESSAGE(unknown.contains("error"), unknown.dump());
			CHECK(unknown["error"]["code"] == Json(-32001));
			const std::string hint = JsonReader(unknown["error"]["data"]).ReadMember<std::string>("hint").value_or(std::string());
			CHECK(hint.find("did you mean") != std::string::npos);
			CHECK(hint.find("'engine://Environments/Studio'") != std::string::npos);
			CHECK(hint.find("'engine://Environments/Sky'") != std::string::npos);

			const Json far = setup.Request("asset.info", Json{ { "asset", "engine://Qqqqqqqqqqqqqqqqqqqqqqqq" } });
			CHECK(far["error"]["code"] == Json(-32001));
			CHECK(far["error"]["data"]["hint"] == Json("asset.list {dir: \"engine://\"} lists the built-in assets"));

			const Json component = setup.Request("entity.create", ParseAssetMethodJson(R"({"name": "Box", "components": {"MeshRenderer": {"Mesh": "engine://Meshes/Cub"}}})"));
			REQUIRE_MESSAGE(component.contains("error"), component.dump());
			CHECK(component.dump().find("did you mean 'engine://Meshes/Cube'") != std::string::npos);
		}

		// M53 (Docs/Decisions/0072-m53-fonts-from-text.md decision 3I; Roadmap M53's acceptance): asset.info reads what the
		// asset manager published and never imports.
		TEST_CASE("AssetMethods: asset.info reports an asset's cooked bytes and a font's atlas size and glyphs")
		{
			Test::AutomationFixture setup("AssetInfoCooked");
			for (const std::string_view file : { "Textured.gltf", "Textured.bin", "Textures/Checker.png" })
			{
				Result<Buffer> bytes = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Gltf/" + std::string(file)));
				REQUIRE(bytes.has_value());
				const VfsPath path = VfsPath::Create("project", "Assets/Models/" + std::string(file)).value_or(VfsPath());
				REQUIRE(setup.GetEditor().CreateProjectDirectory(path.GetParent()).has_value());
				REQUIRE(setup.GetEditor().WriteProjectFile(path, *bytes).has_value());
			}
			Result<Buffer> glyphs = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Fonts") / "Glyphs.ttf");
			REQUIRE(glyphs.has_value());
			const VfsPath fontPath = VfsPath::Create("project", "Assets/Fonts/Glyphs.ttf").value_or(VfsPath());
			REQUIRE(setup.GetEditor().CreateProjectDirectory(fontPath.GetParent()).has_value());
			REQUIRE(setup.GetEditor().WriteProjectFile(fontPath, *glyphs).has_value());
			// A font whose import fails has nothing published: no bytes, no atlas.
			const Test::ExpectLog failed(LogLevel::Error, "Assets/Fonts/Broken.ttf");
			const VfsPath brokenPath = VfsPath::Create("project", "Assets/Fonts/Broken.ttf").value_or(VfsPath());
			REQUIRE(setup.GetEditor().WriteProjectFile(brokenPath, AsBytes("not a font")).has_value());
			CallOrFail(setup, "project.refreshAssets", Json::object());
			const AssetHandle broken = setup.GetEditor().GetAssets().Resolve("Assets/Fonts/Broken.ttf").value_or(AssetHandle());
			REQUIRE(broken.IsValid());
			CHECK_FALSE(setup.GetEditor().GetAssets().Load(broken).has_value());
			Json unpublished = CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Fonts/Broken.ttf" } });
			CHECK(unpublished["cookedBytes"] == Json(0));
			CHECK(unpublished["font"].is_null());
			const AssetHandle font = setup.GetEditor().GetAssets().Resolve("Assets/Fonts/Glyphs.ttf").value_or(AssetHandle());
			const Result<AssetRef<Asset>> loaded = setup.GetEditor().GetAssets().Load(font);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<FontData> fontData = AssetCast<FontData>(*loaded);
			REQUIRE(fontData != nullptr);

			// Published: the cooked artifact's size, which a bake of the same source and settings reproduces, and the atlas.
			FontBakeReport report;
			const Result<FontData> baked = FontImporter::Bake(*glyphs, {}, "Glyphs.ttf", report);
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			Json info = CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Fonts/Glyphs.ttf" } });
			CHECK(info["cookedBytes"] == Json(CookFont(*baked, FontImporter::Version).size()));
			CHECK(info["font"]["atlasSize"] == Json(fontData->AtlasWidth));
			CHECK(info["font"]["atlasSize"] == Json(report.AtlasSize));
			CHECK(info["font"]["glyphs"] == Json(fontData->IndexedGlyphs.size()));
			CHECK(info["font"]["glyphs"] == Json(report.Glyphs));

			// Another type: its bytes, no font; a procedural built-in: nothing.
			const AssetHandle prefab = setup.GetEditor().GetAssets().Resolve("Assets/Models/Textured.gltf").value_or(AssetHandle());
			REQUIRE(setup.GetEditor().GetAssets().Load(prefab).has_value());
			Json model = CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Models/Textured.gltf" } });
			CHECK(JsonReader(model["cookedBytes"]).ReadInt64().value_or(0) > 0);
			CHECK(model["font"].is_null());
			const std::vector<const AssetRecord*> dependencies = setup.GetEditor().GetAssets().GetRegistry().GetDependencyRecords(prefab);
			REQUIRE_FALSE(dependencies.empty());
			// asset.info names no dependency file (a handle of one is no asset), whose cooked size is 0.
			CHECK(setup.GetEditor().GetAssets().GetCookedSize(dependencies.front()->Metadata.Handle) == 0u);
			REQUIRE(setup.GetEditor().GetAssets().Load(BuiltinAssetHandles::CubeMesh).has_value());
			Json cube = CallOrFail(setup, "asset.info", Json{ { "asset", "engine://Meshes/Cube" } });
			CHECK(cube["cookedBytes"] == Json(0));
		}

		TEST_CASE("AssetMethods: asset.list and asset.info report sub-assets, dependencies and diagnostics")
		{
			Test::AutomationFixture setup("AssetListInfo");
			for (const std::string_view file : { "Textured.gltf", "Textured.bin", "Textures/Checker.png" })
			{
				Result<Buffer> bytes = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Gltf/" + std::string(file)));
				REQUIRE(bytes.has_value());
				const VfsPath path = VfsPath::Create("project", "Assets/Models/" + std::string(file)).value_or(VfsPath());
				REQUIRE(setup.GetEditor().CreateProjectDirectory(path.GetParent()).has_value());
				REQUIRE(setup.GetEditor().WriteProjectFile(path, *bytes).has_value());
			}
			CallOrFail(setup, "project.refreshAssets", Json::object());
			Json listed = CallOrFail(setup, "asset.list", ParseAssetMethodJson(R"({"type": "mesh"})"));
			REQUIRE(listed["assets"].size() >= 1);
			CHECK(listed["assets"][0]["path"].dump().find("Assets/Models/Textured.gltf#mesh:") != std::string::npos);
			Json all = CallOrFail(setup, "asset.list", ParseAssetMethodJson(R"({"subAssets": false, "limit": 1})"));
			CHECK(all["assets"].size() == 1);
			CHECK(all["nextCursor"] != Json(""));

			Json info = CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Models/Textured.gltf" } });
			CHECK(info["asset"]["type"] == Json("Prefab"));
			CHECK(info["importer"] == Json("Gltf"));
			CHECK(info["dependencyFiles"] == ParseAssetMethodJson(R"(["Assets/Models/Textured.bin", "Assets/Models/Textures/Checker.png"])"));
			CHECK_FALSE(info["subAssets"].empty());
			Json unknown = setup.Request("asset.info", Json{ { "asset", "Assets/Models/Missing.gltf" } });
			CHECK(unknown["error"]["code"] == Json(-32001));
		}

		TEST_CASE("AssetMethods: import settings merge, persist and trigger a reimport")
		{
			Test::AutomationFixture setup("AssetImportSettings");
			const VfsPath png = VfsPath::Create("project", "Assets/Normal.png").value_or(VfsPath());
			REQUIRE(setup.GetEditor().WriteProjectFile(png, Test::MakeTestPng(8, 8)).has_value());
			CallOrFail(setup, "project.refreshAssets", Json::object());
			Json settings = CallOrFail(setup, "asset.getImportSettings", Json{ { "asset", "Assets/Normal.png" } });
			CHECK(settings["importer"] == Json("Texture"));
			CHECK(settings["settings"]["Usage"] == Json("Color"));
			Json changed = CallOrFail(setup, "asset.setImportSettings", ParseAssetMethodJson(R"({"asset": "Assets/Normal.png", "settings": {"Usage": "normalmap"}})"));
			CHECK(changed["settings"]["Usage"] == Json("NormalMap"));
			Json invalid = setup.Request("asset.setImportSettings", ParseAssetMethodJson(R"({"asset": "Assets/Normal.png", "settings": {"Usage": "Sometimes"}})"));
			CHECK(invalid["error"]["data"]["issues"][0]["pointer"] == Json("/settings/Usage"));
			Json reimported = CallOrFail(setup, "asset.reimport", Json{ { "asset", "Assets/Normal.png" } });
			CHECK(reimported["asset"]["path"] == Json("Assets/Normal.png"));
		}

		TEST_CASE("AssetMethods: asset.import copies a glTF's dependency closure with dependency metas")
		{
			Test::AutomationFixture setup("AssetImportClosure");
			const std::string source = (Test::GetTestDataPath("Assets/Gltf") / "Textured.gltf").generic_string();
			Json imported = CallOrFail(setup, "asset.import", Json{ { "source", source }, { "destDir", "Assets/Imported" } });
			CHECK(imported["asset"]["type"] == Json("Prefab"));
			CHECK(imported["copiedFiles"] == ParseAssetMethodJson(R"(["Assets/Imported/Textured.bin", "Assets/Imported/Textured.bin.meta",
				"Assets/Imported/Textured.gltf", "Assets/Imported/Textured.gltf.meta", "Assets/Imported/Textures/Checker.png",
				"Assets/Imported/Textures/Checker.png.meta"])"));
			// A rejected URI in the closure refuses the whole import before anything is copied.
			const std::string escaping = (Test::GetTestDataPath("Assets/Gltf") / "ParentEscape.gltf").generic_string();
			Json refused = setup.Request("asset.import", Json{ { "source", escaping }, { "destDir", "Assets/Escaping" } });
			CHECK(refused["error"]["data"]["errorCode"] == Json("ImportFailed"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Escaping").value_or(VfsPath())));
		}

		TEST_CASE("AssetMethods: asset.setImportSettings on an instanced glTF updates its instances in the same undo step")
		{
			Test::AutomationFixture setup("AssetSettingsInstances");
			WriteGltfFixture(setup, "Box.glb");
			CallOrFail(setup, "project.refreshAssets", Json::object());
			Json instance = CallOrFail(setup, "prefab.instantiate", Json{ { "prefab", "Assets/Models/Box.glb" } });
			const Json root = instance["entity"]["id"];
			const Json boundsParams = Json{ { "entities", Json::array({ root }) } };
			Json before = CallOrFail(setup, "entity.bounds", boundsParams);
			REQUIRE(before["bounds"][0]["hasBounds"] == Json(true));

			// Scale is prefab content (baked by GltfImporter), so the placed instance follows it at once, in one undo step.
			Json changed = CallOrFail(setup, "asset.setImportSettings", ParseAssetMethodJson(R"({"asset": "Assets/Models/Box.glb", "settings": {"Scale": 0.5}})"));
			CHECK(changed["settings"]["Scale"] == Json(0.5f));
			Json after = CallOrFail(setup, "entity.bounds", boundsParams);
			CHECK(after["bounds"][0]["size"][0] == Json(JsonReader(before["bounds"][0]["size"][0]).ReadFloat().value_or(0.0f) * 0.5f));
			CHECK(setup.GetEditor().IsSceneDirty());

			// One undo restores the settings and the instance.
			REQUIRE(setup.Call("edit.undo", Json{ { "steps", 1 } }).has_value());
			CHECK(CallOrFail(setup, "asset.getImportSettings", Json{ { "asset", "Assets/Models/Box.glb" } })["settings"]["Scale"] == Json(1.0f));
			CHECK(CallOrFail(setup, "entity.bounds", boundsParams)["bounds"][0]["size"] == before["bounds"][0]["size"]);
		}

		// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 10; the review of W35.2, its finding 6): an override that
		// a new import setting leaves without a target is dropped by the rebuild of the instance, and asset.setImportSettings
		// reports it in its result. MergeMeshes draws the merged mesh from the prefab root, so the glTF's node no longer has a
		// MeshRenderer and the instance's override of one is stale.
		TEST_CASE("AssetMethods: asset.setImportSettings reports the overrides its rebuild of the asset's instances drops")
		{
			Test::AutomationFixture setup("AssetSettingsDropsOverride");
			WriteGltfFixture(setup, "Box.glb");
			CallOrFail(setup, "project.refreshAssets", Json::object());
			const Json instance = CallOrFail(setup, "prefab.instantiate", Json{ { "prefab", "Assets/Models/Box.glb" } })["entity"];
			Scene& scene = setup.GetEditor().GetScene();
			const Entity root = scene.FindEntityByPath(JsonReader(instance["path"]).ReadString().value_or(std::string()));
			REQUIRE(root.IsValid());
			REQUIRE(root.GetChildren().size() == 1);
			const std::string node = scene.GetEntityPath(scene.FindEntityByID(root.GetChildren()[0]));
			CallOrFail(setup, "entity.update", Json{ { "entity", node }, { "components", Json{ { "MeshRenderer", Json{ { "CastShadows", false } } } } } });

			const Json changed = CallOrFail(setup, "asset.setImportSettings", Json{ { "asset", "Assets/Models/Box.glb" }, { "settings", Json{ { "MergeMeshes", true } } } });
			REQUIRE(changed["rebuildDiagnostics"].size() == 1);
			const Json& dropped = changed["rebuildDiagnostics"][0];
			CHECK(dropped["code"] == Json("PREFAB_STALE_OVERRIDE"));
			CHECK(dropped["entity"] == instance["id"]);
			CHECK(dropped["scene"] == Json("Assets/Scenes/Main.scene"));
			CHECK(JsonReader(dropped["pointer"]).ReadString().value_or(std::string()).starts_with("/Components/Prefab/Overrides/"));
		}

		// Docs/Decisions/0031-m20-contract.md decision 8 (W20.1's integration left it to W20.2's stream S-B): a new version of
		// a prefab rewrites every prefab nesting it, also when an import setting gives it that version. The scene holds the glTF
		// only nested in a Room instance, so it has no outermost instance of it; Room.prefab and the room still follow its new
		// Scale (node translations are scaled, GltfImporter.h) in the same undo step, and one undo restores both.
		TEST_CASE("AssetMethods: asset.setImportSettings of a glTF a prefab nests rewrites that prefab and its instances in one undo step")
		{
			Test::AutomationFixture setup("AssetSettingsNestedGltf");
			EditorContext& editor = setup.GetEditor();
			const std::filesystem::path roomFile = CreateRoomNestingHierarchy(setup);
			const Result<std::string> roomBefore = FileSystem::ReadText(roomFile);
			REQUIRE(roomBefore.has_value());
			CHECK(ReadBaseHeight(setup, "/Room") == doctest::Approx(1.0f));

			const size_t steps = editor.GetHistory().GetUndoCount();
			CallOrFail(setup, "asset.setImportSettings", ParseAssetMethodJson(R"({"asset": "Assets/Models/Hierarchy.gltf", "settings": {"Scale": 0.5}})"));
			CHECK(editor.GetHistory().GetUndoCount() == steps + 1);
			CHECK(FileSystem::ReadText(roomFile).value_or(std::string()) != *roomBefore);
			CHECK(ReadBaseHeight(setup, "/Room") == doctest::Approx(0.5f));

			REQUIRE(setup.Call("edit.undo", Json{ { "steps", 1 } }).has_value());
			CHECK(FileSystem::ReadText(roomFile).value_or(std::string()) == *roomBefore);
			CHECK(ReadBaseHeight(setup, "/Room") == doctest::Approx(1.0f));
		}

		// Decision 8 for asset.reimport: a glTF changed by another program and imported again rewrites the prefab nesting it,
		// and the scene's instance of that prefab follows, as an undo step of its own ("Update Prefab Instances").
		TEST_CASE("AssetMethods: asset.reimport of a glTF a prefab nests rewrites that prefab and its instances")
		{
			Test::AutomationFixture setup("AssetReimportNestedGltf");
			const std::filesystem::path roomFile = CreateRoomNestingHierarchy(setup);
			const Result<std::string> roomBefore = FileSystem::ReadText(roomFile);
			REQUIRE(roomBefore.has_value());

			// Another program moves the glTF's Base node up.
			const std::filesystem::path gltfFile = setup.GetEditorFixture().GetProjectRoot() / "Assets/Models/Hierarchy.gltf";
			const Result<std::string> gltfText = FileSystem::ReadText(gltfFile);
			REQUIRE(gltfText.has_value());
			Json gltf = ParseAssetMethodJson(*gltfText);
			REQUIRE(gltf["nodes"][0]["name"] == Json("Base"));
			gltf["nodes"][0]["translation"][1] = 2.0;
			const std::string changed = gltf.dump(2);
			REQUIRE(FileSystem::WriteFileAtomic(gltfFile, AsBytes(changed), {}).has_value());

			CallOrFail(setup, "asset.reimport", Json{ { "asset", "Assets/Models/Hierarchy.gltf" } });
			CHECK(FileSystem::ReadText(roomFile).value_or(std::string()) != *roomBefore);
			CHECK(ReadBaseHeight(setup, "/Room") == doctest::Approx(2.0f));
			CHECK(setup.GetEditor().GetHistory().GetUndoLabel().contains("Update Prefab Instances"));
		}

		// World Tree brief 08: once a file was imported, automation could not give the asset new bytes, and deleting and
		// importing it again gave it a new handle, and so new sub-asset handles (Hash64(source handle, key)), which broke every
		// prefab, scene and material referencing them. asset.import {replace: true} writes the new version over the asset's
		// source, keeps its .meta, and the importer keeps every sub-asset handle whose key remains.
		TEST_CASE("AssetMethods: asset.import with replace keeps the source handle and the kept sub-assets' handles")
		{
			Test::AutomationFixture setup("AssetReplaceHandles");
			const Json imported = CallOrFail(setup, "asset.import", ImportKit("V1", false));
			const std::string handle = JsonReader(imported["asset"]["id"]).ReadString().value_or(std::string());
			const std::map<std::string, std::string> before = ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf");
			const Buffer binMeta = ReadProjectBytes(setup, "Assets/Kit/Kit.bin.meta");
			const Json settings = CallOrFail(setup, "asset.getImportSettings", Json{ { "asset", "Assets/Kit/Kit.gltf" } })["settings"];
			const size_t steps = setup.GetEditor().GetHistory().GetUndoCount();

			const Json replaced = CallOrFail(setup, "asset.import", ImportKit("V2", true));
			CHECK(replaced["asset"] == Json{ { "id", handle }, { "path", "Assets/Kit/Kit.gltf" }, { "type", "Prefab" } });
			CHECK(ReadKeys(replaced["keptSubAssets"]) == std::vector<std::string>{ "animation:0:Wave", "material:0:StripMaterial", "mesh:0:Strip", "skin:0", "texture:0" });
			for (const auto& [key, id] : ReadKeyIds(replaced["keptSubAssets"]))
			{
				CAPTURE(key);
				CHECK(id == before.at(key));
			}
			CHECK(ReadKeys(replaced["addedSubAssets"]) == std::vector<std::string>{ "material:1:CapMaterial", "mesh:1:Cap" });
			CHECK(ReadKeys(replaced["removedSubAssets"]) == std::vector<std::string>{ "material:1:PanelMaterial", "mesh:1:Panel" });
			CHECK(ReadKeyIds(replaced["removedSubAssets"])["mesh:1:Panel"] == before.at("mesh:1:Panel"));
			CHECK(replaced["removedSubAssets"][1]["type"] == Json("Mesh"));
			// Only the changed files are written: the source, its buffer in place and the new image with its dependency meta.
			CHECK(replaced["copiedFiles"] == ParseAssetMethodJson(R"(["Assets/Kit/Kit.bin", "Assets/Kit/Kit.gltf", "Assets/Kit/Textures/Cap.png",
				"Assets/Kit/Textures/Cap.png.meta"])"));
			CHECK(replaced["unreferencedFiles"] == ParseAssetMethodJson(R"(["Assets/Kit/Textures/Panel.png"])"));
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == steps + 1);
			CHECK(setup.GetEditor().GetHistory().GetUndoLabel().contains("Replace Asset 'Kit.gltf'"));

			// The files hold V2's bytes; the asset, its settings and its buffer's dependency meta are unchanged, and the image V2
			// no longer references stays.
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf") == ReadReplaceFixture("V2", "Kit.gltf"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.bin") == ReadReplaceFixture("V2", "Kit.bin"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.bin.meta") == binMeta);
			CHECK(ProjectFileExists(setup, "Assets/Kit/Textures/Panel.png"));
			const Json info = CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Kit/Kit.gltf" } });
			CHECK(info["asset"]["id"] == Json(handle));
			CHECK(info["settings"] == settings);
			std::map<std::string, std::string> after = ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf");
			CHECK_FALSE(after.contains("mesh:1:Panel"));
			CHECK(after.at("mesh:0:Strip") == before.at("mesh:0:Strip"));
			CHECK(after.at("mesh:1:Cap") == ReadKeyIds(replaced["addedSubAssets"])["mesh:1:Cap"]);
		}

		// Brief 08: a prefab (a kit piece) that references a kept mesh keeps working and shows the new version of the mesh, and
		// the instances of the glTF itself follow its new content (asset.reimport's update of the instances, a step of its own).
		TEST_CASE("AssetMethods: a prefab referencing a kept mesh of a replaced glTF shows the new mesh and the glTF's instances follow")
		{
			Test::AutomationFixture setup("AssetReplacePrefab");
			CallOrFail(setup, "asset.import", ImportKit("V1", false));
			CallOrFail(setup, "entity.create", ParseAssetMethodJson(R"({"name": "Piece", "components": {"MeshRenderer": {"Mesh": "Assets/Kit/Kit.gltf#mesh:0:Strip"}}})"));
			CallOrFail(setup, "prefab.create", Json{ { "entity", "/Piece" }, { "path", "Assets/Prefabs/Piece.prefab" }, { "replaceWithInstance", true } });
			CallOrFail(setup, "prefab.instantiate", Json{ { "prefab", "Assets/Kit/Kit.gltf" } });
			const auto width = [&setup]()
			{
				const Json bounds = CallOrFail(setup, "entity.bounds", Json{ { "entities", Json::array({ "/Piece" }) } });
				REQUIRE(bounds["bounds"][0]["hasBounds"] == Json(true));
				return JsonReader(bounds["bounds"][0]["size"][0]).ReadFloat().value_or(0.0f);
			};
			CHECK(width() == doctest::Approx(1.0f));
			CHECK(setup.Call("entity.get", Json{ { "entity", "/Kit/Panel" } }).has_value());

			CallOrFail(setup, "asset.import", ImportKit("V2", true));
			// The same mesh handle, its new version: V2's strip is twice as wide.
			CHECK(width() == doctest::Approx(2.0f));
			CHECK(setup.Request("entity.get", Json{ { "entity", "/Kit/Panel" } })["error"]["data"]["errorCode"] == Json("NotFound"));
			CHECK(setup.Call("entity.get", Json{ { "entity", "/Kit/Cap" } }).has_value());
			CHECK(setup.GetEditor().GetHistory().GetUndoLabel().contains("Update Prefab Instances"));
		}

		// Brief 08: a sub-asset whose key the new version lacks is reported by the replace, and what still references it by
		// project.validate's existing code for a reference no registry knows (ASSET_MISSING).
		TEST_CASE("AssetMethods: a replace lists the sub-assets it removed and project.validate reports their references")
		{
			Test::AutomationFixture setup("AssetReplaceRemoved");
			CallOrFail(setup, "asset.import", ImportKit("V1", false));
			const std::string panel = ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf").at("mesh:1:Panel");
			const Json old = CallOrFail(setup, "entity.create", ParseAssetMethodJson(R"({"name": "Old", "components": {"MeshRenderer": {"Mesh": "Assets/Kit/Kit.gltf#mesh:1:Panel"}}})"));
			const auto missing = [&setup, &panel]()
			{
				std::vector<Json> found;
				for (const Json& diagnostic : CallOrFail(setup, "project.validate", Json::object())["diagnostics"])
				{
					if (diagnostic["code"] == Json("ASSET_MISSING") && diagnostic["asset"] == Json(panel))
						found.push_back(diagnostic);
				}
				return found;
			};
			CHECK(missing().empty());

			// The reference to the removed mesh gets the Mesh placeholder from now on, which is logged once.
			const Test::ExpectLog placeholder(LogLevel::Error, std::format("ASSET_MISSING: asset {} is missing", panel));
			const Json replaced = CallOrFail(setup, "asset.import", ImportKit("V2", true));
			REQUIRE(replaced["removedSubAssets"].size() == 2);
			CHECK(replaced["removedSubAssets"][1] == Json{ { "key", "mesh:1:Panel" }, { "id", panel }, { "type", "Mesh" } });
			const std::vector<Json> reported = missing();
			REQUIRE(reported.size() == 1);
			CHECK(reported[0]["entity"] == old["entity"]["id"]);
			CHECK(reported[0]["component"] == Json("MeshRenderer"));
		}

		// Brief 08: one undo step restores the previous bytes of every file the replace wrote (and removes the file it added),
		// and the reimport its restore schedules gives back the previous sub-assets with their handles; redo applies it again.
		TEST_CASE("AssetMethods: undo of a replace restores the previous bytes and sub-assets and redo applies it again")
		{
			Test::AutomationFixture setup("AssetReplaceUndo");
			CallOrFail(setup, "asset.import", ImportKit("V1", false));
			const std::map<std::string, std::string> before = ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf");
			const Json replaced = CallOrFail(setup, "asset.import", ImportKit("V2", true));
			const std::map<std::string, std::string> after = ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf");
			const Buffer capMeta = ReadProjectBytes(setup, "Assets/Kit/Textures/Cap.png.meta");
			REQUIRE_FALSE(capMeta.empty());

			REQUIRE(setup.Call("edit.undo", Json::object()).has_value());
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf") == ReadReplaceFixture("V1", "Kit.gltf"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.bin") == ReadReplaceFixture("V1", "Kit.bin"));
			CHECK_FALSE(ProjectFileExists(setup, "Assets/Kit/Textures/Cap.png"));
			CHECK_FALSE(ProjectFileExists(setup, "Assets/Kit/Textures/Cap.png.meta"));
			CHECK(ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf") == before);

			REQUIRE(setup.Call("edit.redo", Json::object()).has_value());
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf") == ReadReplaceFixture("V2", "Kit.gltf"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.bin") == ReadReplaceFixture("V2", "Kit.bin"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Textures/Cap.png.meta") == capMeta);
			CHECK(ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf") == after);
			CHECK(after.at("mesh:1:Cap") == ReadKeyIds(replaced["addedSubAssets"])["mesh:1:Cap"]);
		}

		// Brief 08: a replace keeps the asset's import settings unless it is given settings, which then replace them as for a
		// first import (merged over the importer's defaults) in the replace's undo step; a replace that changes no byte writes
		// nothing and records no undo step.
		TEST_CASE("AssetMethods: a replace keeps the import settings unless given new ones and writes only the files that change")
		{
			Test::AutomationFixture setup("AssetReplaceSettings");
			Json first = ImportKit("V1", false);
			first["settings"] = Json{ { "Scale", 2.0 } };
			CallOrFail(setup, "asset.import", first);
			const auto settings = [&setup]()
			{
				return CallOrFail(setup, "asset.getImportSettings", Json{ { "asset", "Assets/Kit/Kit.gltf" } })["settings"];
			};
			const Json kept = CallOrFail(setup, "asset.import", ImportKit("V2", true));
			CHECK(settings()["Scale"] == Json(2.0f));
			CHECK_FALSE(kept["copiedFiles"].dump().contains("Kit.gltf.meta"));

			Json withSettings = ImportKit("V2", true);
			withSettings["settings"] = Json{ { "GenerateMissingTangents", false } };
			const Json changed = CallOrFail(setup, "asset.import", withSettings);
			CHECK(changed["copiedFiles"] == ParseAssetMethodJson(R"(["Assets/Kit/Kit.gltf.meta"])"));
			CHECK(changed["undoIndex"] != Json(0));
			CHECK(settings()["Scale"] == Json(1.0f));
			CHECK(settings()["GenerateMissingTangents"] == Json(false));

			// The same bytes and settings again: nothing to write, no undo step, and every sub-asset kept.
			const size_t steps = setup.GetEditor().GetHistory().GetUndoCount();
			const Json same = CallOrFail(setup, "asset.import", withSettings);
			CHECK(same["copiedFiles"] == Json::array());
			CHECK(same["undoIndex"] == Json(0));
			CHECK(same["addedSubAssets"] == Json::array());
			CHECK(same["removedSubAssets"] == Json::array());
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == steps);

			REQUIRE(setup.Call("edit.undo", Json::object()).has_value());
			CHECK(settings()["Scale"] == Json(2.0f));
			CHECK(settings()["GenerateMissingTangents"] == Json(true));
		}

		// The lead's review of brief 08: a replace never writes a file that does not import. It imports the new bytes in the
		// dry-run sandbox first, as its dry run does, so a file whose import fails is refused with ImportFailed at /source and
		// nothing changes: the files, the .meta, the handle, the sub-asset handles and the undo stack.
		TEST_CASE("AssetMethods: a replace whose new file does not import is refused and writes nothing")
		{
			Test::AutomationFixture setup("AssetReplaceBroken");
			const Json imported = CallOrFail(setup, "asset.import", ImportKit("V1", false));
			const std::map<std::string, std::string> before = ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf");
			const Buffer meta = ReadProjectBytes(setup, "Assets/Kit/Kit.gltf.meta");
			const size_t steps = setup.GetEditor().GetHistory().GetUndoCount();

			// The import in the sandbox fails as any import does, logged once.
			const Test::ExpectLog failed(LogLevel::Error, "ASSET_IMPORT_FAILED Assets/Kit/Kit.gltf");
			const Json refused = setup.Request("asset.import", Json{ { "source", ReplaceFixture("Broken") }, { "destDir", "Assets/Kit" }, { "replace", true } });
			REQUIRE_MESSAGE(refused.contains("error"), refused.dump());
			const Json& data = refused["error"]["data"];
			CHECK(data["errorCode"] == Json("ImportFailed"));
			const bool atSource = data.contains("location") && data["location"].contains("pointer") && data["location"]["pointer"] == Json("/source");
			CHECK_MESSAGE(atSource, refused.dump());
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf") == ReadReplaceFixture("V1", "Kit.gltf"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.bin") == ReadReplaceFixture("V1", "Kit.bin"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf.meta") == meta);
			CHECK(CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Kit/Kit.gltf" } })["asset"]["id"] == imported["asset"]["id"]);
			CHECK(ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf") == before);
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == steps);
		}

		// Brief 08: dryRun reports what a replace would do (the sub-assets kept, added and removed, the files it writes and those
		// it leaves unreferenced) without writing anything or recording an undo step; the replace then reports the same.
		TEST_CASE("AssetMethods: a dry run of a replace writes nothing and lists the changes the replace makes")
		{
			Test::AutomationFixture setup("AssetReplaceDryRun");
			CallOrFail(setup, "asset.import", ImportKit("V1", false));
			const std::map<std::string, std::string> before = ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf");
			const Buffer gltf = ReadProjectBytes(setup, "Assets/Kit/Kit.gltf");
			const Buffer meta = ReadProjectBytes(setup, "Assets/Kit/Kit.gltf.meta");
			const size_t steps = setup.GetEditor().GetHistory().GetUndoCount();

			Json params = ImportKit("V2", true);
			params["dryRun"] = true;
			const Json dry = CallOrFail(setup, "asset.import", params);
			CHECK(dry["dryRun"] == Json(true));
			CHECK(dry["undoIndex"] == Json(0));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf") == gltf);
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf.meta") == meta);
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.bin") == ReadReplaceFixture("V1", "Kit.bin"));
			CHECK_FALSE(ProjectFileExists(setup, "Assets/Kit/Textures/Cap.png"));
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == steps);
			CHECK(ReadSubAssetIds(setup, "Assets/Kit/Kit.gltf") == before);

			const Json replaced = CallOrFail(setup, "asset.import", ImportKit("V2", true));
			for (const std::string_view member : { "asset", "subAssets", "keptSubAssets", "addedSubAssets", "removedSubAssets", "copiedFiles", "unreferencedFiles" })
			{
				CAPTURE(member);
				CHECK(dry[std::string(member)] == replaced[std::string(member)]);
			}
			CHECK(ReadKeys(dry["removedSubAssets"]) == std::vector<std::string>{ "material:1:PanelMaterial", "mesh:1:Panel" });
		}

		// Brief 08's refusals, each located at its param and writing nothing: no imported asset at the destination (NotFound),
		// a new file another importer takes (a type change), a dependency file named as the asset, a closure file that belongs to
		// another asset, a destination outside Assets/; and asset.import's own: a read-only editor refuses the replace and
		// previews it.
		TEST_CASE("AssetMethods: asset.import with replace refuses what it cannot replace and writes nothing")
		{
			Test::AutomationFixture setup("AssetReplaceRefusals");
			CallOrFail(setup, "asset.import", ImportKit("V1", false));
			const size_t steps = setup.GetEditor().GetHistory().GetUndoCount();
			const auto refuse = [&setup](const Json& params, std::string_view code, std::string_view pointer)
			{
				const Json refused = setup.Request("asset.import", params);
				REQUIRE_MESSAGE(refused.contains("error"), refused.dump());
				CHECK(refused["error"]["data"]["errorCode"] == Json(code));
				CHECK(refused["error"]["data"]["issues"][0]["pointer"] == Json(pointer));
				return refused;
			};
			const Json nothing = refuse(Json{ { "source", ReplaceFixture("V2") }, { "destDir", "Assets/Other" }, { "replace", true } }, "NotFound", "/destDir");
			CHECK(nothing["error"]["data"]["issues"][0]["message"].dump().contains("Assets/Other/Kit.gltf"));
			const Json typeChange = refuse(Json{ { "source", ReplaceFixture("V1", "Textures/Panel.png") }, { "destDir", "Assets/Kit/Kit.gltf" }, { "replace", true } },
				"InvalidArgument", "/source");
			CHECK(typeChange["error"]["data"]["issues"][0]["message"].dump().contains("takes the Texture importer"));
			refuse(Json{ { "source", ReplaceFixture("V2", "Kit.bin") }, { "destDir", "Assets/Kit/Kit.bin" }, { "replace", true } }, "InvalidArgument", "/destDir");
			refuse(Json{ { "source", ReplaceFixture("V2") }, { "destDir", "Library/Kit" }, { "replace", true } }, "InvalidArgument", "/destDir");
			// Where V2's image goes, another asset's texture: a replace never changes another asset's file.
			const VfsPath cap = VfsPath::Create("project", "Assets/Kit/Textures/Cap.png").value_or(VfsPath());
			REQUIRE(setup.GetEditor().WriteProjectFile(cap, Test::MakeTestPng(4, 4)).has_value());
			CallOrFail(setup, "project.refreshAssets", Json::object());
			const Json foreign = refuse(ImportKit("V2", true), "AlreadyExists", "/source");
			CHECK(foreign["error"]["data"]["issues"][0]["message"].dump().contains("Assets/Kit/Textures/Cap.png"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf") == ReadReplaceFixture("V1", "Kit.gltf"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.bin") == ReadReplaceFixture("V1", "Kit.bin"));
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == steps);

			// A read-only editor refuses the replace, as it refuses every import, and previews it.
			CallOrFail(setup, "asset.delete", Json{ { "asset", "Assets/Kit/Textures/Cap.png" } });
			EditorContext& editor = setup.GetEditor();
			const std::filesystem::path projectFile = editor.GetProject().GetProjectFile();
			REQUIRE(editor.CloseProject().has_value());
			Result<Scope<LoadedProject>> project = ProjectManager::OpenProject(projectFile,
				{ .ReadOnly = true, .StrictUnknowns = false, .ReadOnlyCacheDirectory = setup.GetEditorFixture().GetDirectory().GetPath() / "Private" },
				setup.GetEditorFixture().GetEngine().GetTypeRegistry());
			REQUIRE(project.has_value());
			REQUIRE(editor.OpenProject(std::move(*project)).has_value());
			const Json denied = setup.Request("asset.import", ImportKit("V2", true));
			CHECK(denied["error"]["data"]["errorCode"] == Json("PermissionDenied"));
			Json preview = ImportKit("V2", true);
			preview["dryRun"] = true;
			const Json previewed = CallOrFail(setup, "asset.import", preview);
			CHECK(ReadKeys(previewed["addedSubAssets"]) == std::vector<std::string>{ "material:1:CapMaterial", "mesh:1:Cap" });
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf") == ReadReplaceFixture("V1", "Kit.gltf"));
			CHECK_FALSE(ProjectFileExists(setup, "Assets/Kit/Textures/Cap.png"));
		}

		// Brief 08 keeps asset.import without replace as it was: a destination that exists is AlreadyExists at /destDir (its
		// hint now names replace: true), and a first import cannot be dry-run.
		TEST_CASE("AssetMethods: asset.import without replace refuses an existing destination as before, its hint naming replace")
		{
			Test::AutomationFixture setup("AssetImportExisting");
			CallOrFail(setup, "asset.import", ImportKit("V1", false));
			const size_t steps = setup.GetEditor().GetHistory().GetUndoCount();
			const Json again = setup.Request("asset.import", ImportKit("V2", false));
			REQUIRE_MESSAGE(again.contains("error"), again.dump());
			CHECK(again["error"]["data"]["errorCode"] == Json("AlreadyExists"));
			CHECK(again["error"]["data"]["issues"][0]["pointer"] == Json("/destDir"));
			CHECK(again["error"]["data"]["issues"][0]["message"].dump().contains("'Assets/Kit/Kit.gltf' already exists"));
			CHECK(again["error"]["data"]["hint"].dump().contains("replace: true"));
			CHECK(ReadProjectBytes(setup, "Assets/Kit/Kit.gltf") == ReadReplaceFixture("V1", "Kit.gltf"));

			Json dry{ { "source", ReplaceFixture("V2") }, { "destDir", "Assets/Fresh" }, { "dryRun", true } };
			const Json unsupported = setup.Request("asset.import", dry);
			CHECK(unsupported["error"]["data"]["errorCode"] == Json("Unsupported"));
			CHECK_FALSE(ProjectFileExists(setup, "Assets/Fresh"));
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == steps);
		}

		TEST_CASE("AssetMethods: asset.move refuses a standalone texture that a glTF finds by path")
		{
			Test::AutomationFixture setup("AssetMovePathDependent");
			// The image gets its own Texture meta first; the glTF that references it arrives later and reuses it by path.
			WriteGltfFixture(setup, "Textures/Shared.png");
			CallOrFail(setup, "project.refreshAssets", Json::object());
			WriteGltfFixture(setup, "StandaloneTexture.gltf");
			CallOrFail(setup, "project.refreshAssets", Json::object());
			CallOrFail(setup, "asset.reimport", Json{ { "asset", "Assets/Models/StandaloneTexture.gltf" } });

			Json refused = setup.Request("asset.move", Json{ { "asset", "Assets/Models/Textures/Shared.png" }, { "path", "Assets/Shared.png" } });
			CHECK(refused["error"]["data"]["errorCode"] == Json("InvalidState"));
			CHECK(refused["error"]["message"].dump().find("Assets/Models/StandaloneTexture.gltf") != std::string::npos);
			CHECK(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Models/Textures/Shared.png").value_or(VfsPath())));
			CHECK_FALSE(setup.GetEditor().GetHistory().CanUndo());
		}

		TEST_CASE("AssetMethods: references, folders, cursors and destinations are validated")
		{
			Test::AutomationFixture setup("AssetValidation");
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Red.material"})"));
			CHECK(setup.Request("asset.info", Json{ { "asset", "" } })["error"]["code"] == Json(-32602));
			CHECK(setup.Request("asset.info", Json{ { "asset", "Library/Red.material" } })["error"]["code"] == Json(-32602));
			Json misspelt = setup.Request("asset.info", Json{ { "asset", "Assets/Rad.material" } });
			CHECK(misspelt["error"]["code"] == Json(-32001));
			CHECK(misspelt["error"]["data"]["hint"].dump().find("Assets/Red.material") != std::string::npos);

			CHECK(setup.Request("asset.list", Json{ { "dir", "Library" } })["error"]["code"] == Json(-32602));
			CHECK(setup.Request("asset.list", Json{ { "dir", "Assets/Missing" } })["error"]["code"] == Json(-32001));
			CHECK(setup.Request("asset.list", Json{ { "cursor", "page two" } })["error"]["code"] == Json(-32602));
			CHECK(setup.Request("asset.list", Json{ { "limit", 0 } })["error"]["code"] == Json(-32602));
			Json listed = CallOrFail(setup, "asset.list", ParseAssetMethodJson(R"({"type": "Material", "recursive": false})"));
			CHECK(listed["total"] == Json(1));
			CHECK(listed["nextCursor"] == Json(""));

			// Built-ins have no .meta to change, a move keeps the extension, and a material has no import settings to patch with
			// a non-object.
			CHECK(setup.Request("asset.getImportSettings", Json{ { "asset", "engine://Meshes/Cube" } })["error"]["code"] == Json(-32602));
			CHECK(setup.Request("asset.move", Json{ { "asset", "Assets/Red.material" }, { "path", "Assets/Red.png" } })["error"]["code"] == Json(-32602));
			CHECK(setup.Request("asset.setProperties", Json{ { "asset", "Assets/Red.material" }, { "values", 3 } })["error"]["code"] == Json(-32602));
			Json created = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Scene", "path": "Assets/Red.scene", "values": {}})"));
			CHECK(created["error"]["code"] == Json(-32602));
			Json taken = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Red.material"})"));
			CHECK(taken["error"]["code"] == Json(-32004));

			// An unchanged patch writes nothing and records no undo step.
			const size_t undoCount = setup.GetEditor().GetHistory().GetUndoCount();
			Json same = CallOrFail(setup, "asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Red.material", "values": {"Roughness": 0.5}})"));
			CHECK(same["undoIndex"] == Json(0));
			CHECK(setup.GetEditor().GetHistory().GetUndoCount() == undoCount);
		}

		// Docs/Decisions/0067-phase-9-setup-skerries-follow-ups.md decision 1 item 8 (M46's 6,000 path ops took more than 20
		// minutes, each refreshing the whole project's assets): a request rescans Assets/ at its first project-path
		// reference, whether the paths are asset params, values in component data or an edit.batch's ops, and not again until
		// the editor writes a file; the next request rescans again, and outside a request every refresh rescans.
		TEST_CASE("AssetMethods: a request naming many assets by path refreshes the project's assets once")
		{
			Test::AutomationFixture setup("AssetRefreshOncePerRequest");
			for (int index = 0; index < 4; ++index)
				CallOrFail(setup, "asset.create", Json{ { "type", "Material" }, { "path", std::format("Assets/Materials/M{}.material", index) } });
			CallOrFail(setup, "entity.create", Json{ { "name", "Crate" } });
			CallOrFail(setup, "prefab.create", Json{ { "entity", "/Crate" }, { "path", "Assets/Prefabs/Crate.prefab" } });
			EditorContext& editor = setup.GetEditor();
			const EditorAssetManager& assets = editor.GetAssets();

			// One request naming four materials in its component data.
			Json materials = Json::array();
			for (int index = 0; index < 4; ++index)
				materials.push_back(std::format("Assets/Materials/M{}.material", index));
			uint64_t before = assets.GetRefreshCount();
			CallOrFail(setup, "entity.create", Json{ { "name", "Painted" }, { "components", MeshRendererWithMaterials(materials) } });
			CHECK(assets.GetRefreshCount() == before + 1);

			// One batch of sixteen ops, each naming an asset by path: a prefab param, or a material in component data.
			Json ops = Json::array();
			for (int index = 0; index < 8; ++index)
			{
				ops.push_back(BatchOp("prefab.instantiate", Json{ { "prefab", "Assets/Prefabs/Crate.prefab" } }));
				const Json material = Json::array({ std::format("Assets/Materials/M{}.material", index % 4) });
				ops.push_back(BatchOp("entity.create", Json{ { "name", std::format("Piece{}", index) }, { "components", MeshRendererWithMaterials(material) } }));
			}
			before = assets.GetRefreshCount();
			const Json batch = CallOrFail(setup, "edit.batch", Json{ { "label", "Pieces" }, { "ops", ops } });
			CHECK(assets.GetRefreshCount() == before + 1);
			REQUIRE(batch["results"].size() == ops.size());
			const AssetRecord* last = assets.GetRegistry().FindBySourcePath(VfsPath::Create("project", "Assets/Materials/M3.material").value_or(VfsPath()));
			REQUIRE(last != nullptr);
			const Json piece = CallOrFail(setup, "entity.get", Json{ { "entity", "/Piece7" }, { "components", Json::array({ "MeshRenderer" }) } });
			CHECK(piece["entity"]["components"]["MeshRenderer"]["Materials"] == Json::array({ last->Metadata.Handle.ToString() }));

			// The next request rescans again.
			before = assets.GetRefreshCount();
			CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Materials/M0.material" } });
			CHECK(assets.GetRefreshCount() == before + 1);

			// Outside a request, every refresh rescans.
			before = assets.GetRefreshCount();
			REQUIRE(editor.RefreshProjectAssets().has_value());
			REQUIRE(editor.RefreshProjectAssets().has_value());
			CHECK(assets.GetRefreshCount() == before + 2);
		}

		// Decision 1 item 8 keeps §7.3's guarantee: a file another program wrote since the last refresh resolves by path in the
		// next request, and a file the request itself writes makes its next path reference rescan again, so the write's
		// .meta and imports are current for the ops after it.
		TEST_CASE("AssetMethods: a path to a file just written resolves in a request that already refreshed the assets")
		{
			Test::AutomationFixture setup("AssetRefreshFindsWrittenFile");
			CallOrFail(setup, "asset.create", Json{ { "type", "Material" }, { "path", "Assets/Materials/Known.material" } });
			CallOrFail(setup, "entity.create", Json{ { "name", "Painted" }, { "components", MeshRendererWithMaterials(Json::array({ "Assets/Materials/Known.material" })) } });
			EditorContext& editor = setup.GetEditor();
			const EditorAssetManager& assets = editor.GetAssets();

			// Another program writes a material, without its .meta, after that request's refresh.
			const std::filesystem::path materials = editor.GetProject().GetRoot() / "Assets/Materials";
			Result<Buffer> bytes = FileSystem::ReadFile(materials / "Known.material");
			REQUIRE_MESSAGE(bytes.has_value(), bytes.error().ToString());
			REQUIRE(FileSystem::WriteFileAtomic(materials / "Outside.material", *bytes).has_value());
			const VfsPath outside = VfsPath::Create("project", "Assets/Materials/Outside.material").value_or(VfsPath());
			REQUIRE(assets.GetRegistry().FindBySourcePath(outside) == nullptr);

			// A batch naming the known material first and the new file after it: its one refresh finds the file. Then the
			// batch's own asset.create writes a material, and the reference after it rescans again.
			const uint64_t before = assets.GetRefreshCount();
			Json ops = Json::array();
			ops.push_back(BatchOp("entity.update", Json{ { "entity", "/Painted" }, { "components", MeshRendererWithMaterials(Json::array({ "Assets/Materials/Known.material" })) } }));
			ops.push_back(BatchOp("entity.create", Json{ { "name", "Outside" }, { "components", MeshRendererWithMaterials(Json::array({ "Assets/Materials/Outside.material" })) } }));
			ops.push_back(BatchOp("asset.create", Json{ { "type", "Material" }, { "path", "Assets/Materials/Inside.material" } }));
			ops.push_back(BatchOp("entity.create", Json{ { "name", "Inside" }, { "components", MeshRendererWithMaterials(Json::array({ "Assets/Materials/Inside.material" })) } }));
			const Json batch = CallOrFail(setup, "edit.batch", Json{ { "label", "Written" }, { "ops", ops } });
			REQUIRE(batch["results"].size() == 4);
			CHECK(assets.GetRefreshCount() == before + 2);
			const AssetRecord* record = assets.GetRegistry().FindBySourcePath(outside);
			REQUIRE(record != nullptr);
			CHECK(FileSystem::Exists(materials / "Outside.material.meta"));
			const Json written = CallOrFail(setup, "entity.get", Json{ { "entity", "/Outside" }, { "components", Json::array({ "MeshRenderer" }) } });
			CHECK(written["entity"]["components"]["MeshRenderer"]["Materials"] == Json::array({ record->Metadata.Handle.ToString() }));
			const AssetRecord* inside = assets.GetRegistry().FindBySourcePath(VfsPath::Create("project", "Assets/Materials/Inside.material").value_or(VfsPath()));
			REQUIRE(inside != nullptr);
			const Json created = CallOrFail(setup, "entity.get", Json{ { "entity", "/Inside" }, { "components", Json::array({ "MeshRenderer" }) } });
			CHECK(created["entity"]["components"]["MeshRenderer"]["Materials"] == Json::array({ inside->Metadata.Handle.ToString() }));
		}

		// Decision 1 item 8: the request's one refresh does not change what a path that names nothing gets: NotFound at its
		// value with suggestions among the registered paths, also after an earlier reference refreshed, and the batch changes
		// nothing.
		TEST_CASE("AssetMethods: an unknown path fails NotFound in a request that already refreshed the assets")
		{
			Test::AutomationFixture setup("AssetRefreshUnknownPath");
			CallOrFail(setup, "asset.create", Json{ { "type", "Material" }, { "path", "Assets/Materials/Known.material" } });
			EditorContext& editor = setup.GetEditor();
			const size_t entities = editor.GetScene().GetEntityCount();

			const uint64_t before = editor.GetAssets().GetRefreshCount();
			Json ops = Json::array();
			ops.push_back(BatchOp("entity.create", Json{ { "name", "Known" }, { "components", MeshRendererWithMaterials(Json::array({ "Assets/Materials/Known.material" })) } }));
			ops.push_back(BatchOp("entity.create", Json{ { "name", "Unknown" }, { "components", MeshRendererWithMaterials(Json::array({ "Assets/Materials/Knwn.material" })) } }));
			const Json response = setup.Request("edit.batch", Json{ { "label", "Unknown" }, { "ops", ops } });
			CHECK(response["error"]["code"] == Json(-32001));
			CHECK(response["error"]["data"]["failedOp"] == Json(1));
			CHECK(response["error"]["data"]["issues"][0]["pointer"] == Json("/ops/1/params/components/MeshRenderer/Materials/0"));
			CHECK(response["error"]["data"]["hint"].dump().contains("Assets/Materials/Known.material"));
			CHECK(editor.GetAssets().GetRefreshCount() == before + 1);
			CHECK(editor.GetScene().GetEntityCount() == entities);

			// An asset param that names nothing, in a request of its own.
			const Json info = setup.Request("asset.info", Json{ { "asset", "Assets/Materials/Missing.material" } });
			CHECK(info["error"]["code"] == Json(-32001));
			CHECK(info["error"]["data"]["hint"].dump().contains("Assets/Materials/Known.material"));
		}

		TEST_CASE("AssetMethods: an external change of the open scene is reported in _meta until the scene is reloaded")
		{
			Test::AutomationFixture setup("AssetSceneChangedMeta");
			CallOrFail(setup, "project.refreshAssets", Json::object());
			constexpr std::string_view External = R"({
	"Format": "Scene",
	"Version": 1,
	"Name": "Main",
	"Seed": 11,
	"ComponentVersions": {
		"Transform": 1
	},
	"Entities": [
		{
			"ID": "2b00000000000002",
			"Name": "Outside",
			"Parent": null,
			"Active": true,
			"Tags": [],
			"Components": {
				"Transform": {
					"Translation": [1, 2, 3],
					"Rotation": [0, 0, 0, 1],
					"Scale": [1, 1, 1]
				}
			}
		}
	]
}
)";
			EditorContext& editor = setup.GetEditor();
			REQUIRE(FileSystem::WriteFileAtomic(editor.GetProject().GetRoot() / "Assets/Scenes/Main.scene", AsBytes(External)).has_value());
			Json refreshed = setup.Request("project.refreshAssets", Json::object());
			REQUIRE(refreshed.contains("result"));
			CHECK(refreshed["result"]["_meta"]["sceneChangedOnDisk"] == Json(true));
			CHECK_FALSE(editor.GetScene().FindEntityByPath("/Outside").IsValid());

			Json reloaded = setup.Request("scene.open", ParseAssetMethodJson(R"({"path": "Assets/Scenes/Main.scene", "reload": true})"));
			REQUIRE(reloaded.contains("result"));
			CHECK_FALSE(reloaded["result"]["_meta"].contains("sceneChangedOnDisk"));
			CHECK(editor.GetScene().FindEntityByPath("/Outside").IsValid());
		}

		// M12 (Docs/Decisions/0015-m12-decisions.md decision 16): sound effects through asset.create, asset.getProperties and
		// asset.setProperties (Architecture §6.6, §10.3, §13.5) over the .sfx document functions and SoundEffectImporter.
		// (SoundEffect is no longer refused by "asset.create supports dry runs and rejects bad paths and values"; its dry run
		// and its refusals are checked here.)

		TEST_CASE("AssetMethods: asset.create makes a SoundEffect from values over the defaults")
		{
			Test::AutomationFixture setup("AssetCreateSoundEffect");
			const Json dry = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Lock.sfx",
				"values": {"Layers": [{"Duration": 0.1}]}, "dryRun": true})"));
			CHECK(dry["dryRun"] == Json(true));
			CHECK(dry["asset"]["type"] == Json("AudioClip"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Audio/Lock.sfx").value_or(VfsPath())));
			const Json created = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Lock.sfx",
				"values": {"Seed": 3, "Layers": [{"Wave": "Square", "Notes": ["A3:0.05"]}]}})"));
			CHECK(created["asset"]["type"] == Json("AudioClip"));
			CHECK(created["path"] == Json("Assets/Audio/Lock.sfx"));
			CHECK(created["undoIndex"] != Json(0));
			const Result<std::string> text = setup.GetEditor().GetVfs().ReadText(VfsPath::Create("project", "Assets/Audio/Lock.sfx").value_or(VfsPath()));
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			CHECK(text->starts_with("{\n\t\"Format\": \"SoundEffect\",\n\t\"Version\": 1,"));
			// The new clip imports through SoundEffectImporter.
			const Json info = CallOrFail(setup, "asset.info", ParseAssetMethodJson(R"({"asset": "Assets/Audio/Lock.sfx"})"));
			CHECK(info["importer"] == Json("SoundEffect"));
			CHECK(info["diagnostics"].empty());
			// Undo removes the file and its .meta.
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Audio/Lock.sfx").value_or(VfsPath())));
		}

		TEST_CASE("AssetMethods: asset.getProperties and asset.setProperties read and patch a sound effect")
		{
			Test::AutomationFixture setup("AssetSoundEffectProperties");
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Coin.sfx",
				"values": {"Layers": [{"Wave": "Square", "Notes": ["B5:0.05", "E6:0.2"]}]}})"));
			const Json properties = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Audio/Coin.sfx"})"));
			CHECK(properties["values"]["Seed"] == Json(0));
			CHECK(properties["values"]["Volume"] == Json(1.0));
			REQUIRE(properties["values"]["Layers"].size() == 1);
			CHECK(properties["values"]["Layers"][0]["Envelope"]["Sustain"] == Json(1.0));

			const Json patched = CallOrFail(setup, "asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Audio/Coin.sfx", "values": {"Volume": 0.5}})"));
			CHECK(patched["values"]["Volume"] == Json(0.5));
			CHECK(patched["values"]["Layers"].size() == 1);
			CallOrFail(setup, "edit.undo", Json::object());
			const Json undone = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Audio/Coin.sfx"})"));
			CHECK(undone["values"]["Volume"] == Json(1.0));
		}

		TEST_CASE("AssetMethods: invalid sound effect values are ValidationFailed located in them, as a material's are")
		{
			// Both native asset kinds follow one rule: data that breaks the asset's rules is Validation (ValidationFailed,
			// -32003) located under /values; values that are not an object, or that set the file header, are InvalidParams.
			Test::AutomationFixture setup("AssetInvalidSoundEffect");
			const Json badNote = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Bad.sfx",
				"values": {"Layers": [{"Notes": ["Z9:0.1"]}]}})"));
			CHECK(badNote["error"]["code"] == Json(-32003));
			CHECK(badNote["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(badNote["error"]["data"]["issues"][0]["pointer"] == Json("/values/Layers/0/Notes/0"));
			const Json outOfRange = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Loud.sfx",
				"values": {"Volume": 4, "Layers": [{"Duration": 0.1}]}})"));
			CHECK(outOfRange["error"]["code"] == Json(-32003));
			CHECK(outOfRange["error"]["data"]["issues"][0]["pointer"] == Json("/values/Volume"));
			const Json noLayers = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Empty.sfx"})"));
			CHECK(noLayers["error"]["code"] == Json(-32003));
			const Json format = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Bad.sfx",
				"values": {"Version": 2, "Layers": [{"Duration": 0.1}]}})"));
			CHECK(format["error"]["code"] == Json(-32602));
			CHECK(format["error"]["data"]["issues"][0]["pointer"] == Json("/values/Version"));
			const Json notObject = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Bad.sfx", "values": [1]})"));
			CHECK(notObject["error"]["code"] == Json(-32602));
			// A material is not a sound effect: its properties keep their own rules, with the same codes.
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Red.material"})"));
			const Json wrongKind = setup.Request("asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Red.material", "values": {"Layers": []}})"));
			CHECK(wrongKind["error"]["code"] == Json(-32003));
			CHECK(wrongKind["error"]["data"]["issues"][0]["pointer"] == Json("/values/Layers"));
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "SoundEffect", "path": "Assets/Audio/Coin.sfx",
				"values": {"Layers": [{"Duration": 0.1}]}})"));
			const Json badPatch = setup.Request("asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Audio/Coin.sfx", "values": {"Volume": -1}})"));
			CHECK(badPatch["error"]["code"] == Json(-32003));
			CHECK(badPatch["error"]["data"]["issues"][0]["pointer"] == Json("/values/Volume"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Audio/Bad.sfx").value_or(VfsPath())));
		}

		// M18 (Docs/Decisions/0029-m18-contract.md decision 18): sprite sheets through asset.create, asset.getProperties and
		// asset.setProperties, checked by ValidateSpriteSheet and, when their texture is registered and loads, against its size.
		TEST_CASE("AssetMethods: a sprite sheet is created over the defaults and patched, its frames inside a texture that loads")
		{
			Test::AutomationFixture setup("AssetSpriteSheet");
			// Tests/Data's 16 x 8 texture.
			const Result<Buffer> png = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Textures/Rgba.png"));
			REQUIRE_MESSAGE(png.has_value(), png.error().ToString());
			const VfsPath texturePath = VfsPath::Create("project", "Assets/Textures/Rgba.png").value_or(VfsPath());
			REQUIRE(setup.GetEditor().CreateProjectDirectory(texturePath.GetParent()).has_value());
			REQUIRE(setup.GetEditor().WriteProjectFile(texturePath, *png).has_value());
			CallOrFail(setup, "project.refreshAssets", Json::object());
			const std::string texture = JsonReader(CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Textures/Rgba.png" } })["asset"]["id"])
											.ReadString()
											.value_or(std::string());
			REQUIRE(texture.size() == 16);

			// Without values: the empty sheet, every field written.
			const Json empty = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "SpriteSheet", "path": "Assets/Sprites/Empty.spritesheet"})"));
			CHECK(empty["asset"]["type"] == Json("SpriteSheet"));
			const Result<std::string> emptyText = setup.GetEditor().GetVfs().ReadText(VfsPath::Create("project", "Assets/Sprites/Empty.spritesheet").value_or(VfsPath()));
			REQUIRE_MESSAGE(emptyText.has_value(), emptyText.error().ToString());
			CHECK(*emptyText == "{\n\t\"Format\": \"SpriteSheet\",\n\t\"Version\": 1,\n\t\"Texture\": null,\n\t\"Frames\": [],\n\t\"Clips\": []\n}\n");

			// Over the texture: a frame that ends at the texture's corner is inside it; the texture is the sheet's dependency.
			Json values = ParseAssetMethodJson(R"({"Frames": [{"Name": "Corner", "Rect": {"X": 8, "Y": 0, "Width": 8, "Height": 8}}],
				"Clips": [{"Name": "Idle", "Frames": [{"Frame": 0, "Ticks": 4}]}]})");
			values["Texture"] = texture;
			const Json created = CallOrFail(setup, "asset.create", Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sprites/Hero.spritesheet" }, { "values", values } });
			CHECK(created["undoIndex"] != Json(0));
			// A created asset imports at its first use; its import records the texture.
			CallOrFail(setup, "asset.reimport", ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet"})"));
			const Json info = CallOrFail(setup, "asset.info", ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet"})"));
			CHECK(info["importer"] == Json("SpriteSheet"));
			REQUIRE(info["dependencies"].size() == 1);
			CHECK(info["dependencies"][0]["id"] == Json(texture));
			CHECK(info["diagnostics"].empty());
			const Json dependents = CallOrFail(setup, "asset.info", Json{ { "asset", texture } })["dependents"];
			REQUIRE(dependents.size() == 1);
			CHECK(dependents[0]["path"] == Json("Assets/Sprites/Hero.spritesheet"));
			const Json properties = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet"})"));
			CHECK(properties["values"]["Texture"] == Json(texture));
			CHECK(properties["values"]["Frames"][0]["Pivot"] == Json::array({ 0.5, 0.5 }));
			CHECK(properties["values"]["Clips"][0]["Loop"] == Json(true));

			// A frame one texel past the texture's right edge is refused at its Rect, by a create and by a patch, which leaves the
			// file as it was.
			Json outside = values;
			outside["Frames"][0]["Rect"]["X"] = 9;
			const Json refused = setup.Request("asset.create", Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sprites/Outside.spritesheet" }, { "values", outside } });
			CHECK(refused["error"]["code"] == Json(-32003));
			CHECK(refused["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(refused["error"]["data"]["issues"][0]["pointer"] == Json("/values/Frames/0/Rect"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Sprites/Outside.spritesheet").value_or(VfsPath())));
			const Json tall = setup.Request("asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet", "values": {"Frames": [{"Rect": {"X": 0, "Y": 4, "Width": 4, "Height": 5}}]}})"));
			CHECK(tall["error"]["code"] == Json(-32003));
			CHECK(tall["error"]["data"]["issues"][0]["pointer"] == Json("/values/Frames/0/Rect"));
			const Json unchanged = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet"})"));
			CHECK(unchanged["values"]["Frames"][0]["Rect"]["X"] == Json(8));

			// A patch replaces an array whole and is one undo step.
			const Json patched = CallOrFail(setup, "asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet", "values": {"Frames": [{"Rect": {"X": 0, "Y": 0, "Width": 16, "Height": 8}}]}})"));
			CHECK(patched["values"]["Frames"].size() == 1);
			CHECK(patched["values"]["Frames"][0]["Name"] == Json(""));
			CHECK(patched["values"]["Frames"][0]["Rect"]["Width"] == Json(16));
			CHECK(patched["values"]["Clips"][0]["Name"] == Json("Idle"));
			CallOrFail(setup, "edit.undo", Json::object());
			const Json undone = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet"})"));
			CHECK(undone["values"]["Frames"][0]["Name"] == Json("Corner"));

			// A texture that is not registered is not checked (project.validate reports it): only the sheet's own rules apply.
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "SpriteSheet", "path": "Assets/Sprites/Loose.spritesheet",
				"values": {"Texture": "7777000077770001", "Frames": [{"Rect": {"Width": 64, "Height": 64}}]}})"));
			const Json invalid = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "SpriteSheet", "path": "Assets/Sprites/Bad.spritesheet",
				"values": {"Clips": [{"Name": "Run", "Frames": [{"Frame": 0, "Ticks": 1}]}]}})"));
			CHECK(invalid["error"]["code"] == Json(-32003));
			CHECK(invalid["error"]["data"]["issues"][0]["pointer"] == Json("/values/Clips/0/Frames/0/Frame"));
			const Json header = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "SpriteSheet", "path": "Assets/Sprites/Bad.spritesheet",
				"values": {"Format": "SpriteSheet"}})"));
			CHECK(header["error"]["code"] == Json(-32602));
		}

		// Architecture §7.1's asset references (W21.1's review): a sprite sheet's Texture in asset.create's and
		// asset.setProperties' values takes every spelling an AssetRef param takes (MethodRegistry.h convention 13), written to
		// the file as the handle; a reference that names nothing is NotFound, one of another type InvalidParams, located at it.
		TEST_CASE("AssetMethods: a sprite sheet's Texture takes a handle, a project path or an engine path")
		{
			Test::AutomationFixture setup("AssetSpriteSheetTexture");
			const Result<Buffer> png = FileSystem::ReadFile(Test::GetTestDataPath("Assets/Textures/Rgba.png"));
			REQUIRE_MESSAGE(png.has_value(), png.error().ToString());
			const VfsPath texturePath = VfsPath::Create("project", "Assets/Textures/Rgba.png").value_or(VfsPath());
			REQUIRE(setup.GetEditor().CreateProjectDirectory(texturePath.GetParent()).has_value());
			REQUIRE(setup.GetEditor().WriteProjectFile(texturePath, *png).has_value());
			CallOrFail(setup, "project.refreshAssets", Json::object());
			const std::string texture = JsonReader(CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Textures/Rgba.png" } })["asset"]["id"])
											.ReadString()
											.value_or(std::string());
			REQUIRE(texture.size() == 16);

			// A project path, written as the handle it names, its frames checked against that texture.
			const Json frame = ParseAssetMethodJson(R"([{"Name": "Corner", "Rect": {"X": 8, "Y": 0, "Width": 8, "Height": 8}}])");
			CallOrFail(setup, "asset.create", Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sprites/ByPath.spritesheet" }, { "values", Json{ { "Texture", "Assets/Textures/Rgba.png" }, { "Frames", frame } } } });
			const Json byPath = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Sprites/ByPath.spritesheet"})"));
			CHECK(byPath["values"]["Texture"] == Json(texture));
			Json beyond = frame;
			beyond[0]["Rect"]["X"] = 9;
			const Json outside = setup.Request("asset.create", Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sprites/Outside.spritesheet" }, { "values", Json{ { "Texture", "Assets/Textures/Rgba.png" }, { "Frames", beyond } } } });
			CHECK(outside["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(outside["error"]["data"]["issues"][0]["pointer"] == Json("/values/Frames/0/Rect"));

			// An engine path (a built-in sprite texture) through asset.setProperties, and a handle kept as given.
			const Json engine = CallOrFail(setup, "asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Sprites/ByPath.spritesheet", "values": {"Texture": "engine://Textures/SpriteSquare"}})"));
			CHECK(engine["values"]["Texture"] == Json(BuiltinAssetHandles::SpriteSquareTexture.ToString()));
			const Json handle = CallOrFail(setup, "asset.setProperties", Json{ { "asset", "Assets/Sprites/ByPath.spritesheet" }, { "values", Json{ { "Texture", texture } } } });
			CHECK(handle["values"]["Texture"] == Json(texture));

			// A path that names nothing, and an asset that is not a texture, are refused at the Texture, changing nothing.
			const Json missing = setup.Request("asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Sprites/ByPath.spritesheet", "values": {"Texture": "Assets/Textures/Missing.png"}})"));
			CHECK(missing["error"]["data"]["errorCode"] == Json("NotFound"));
			CHECK(missing["error"]["data"]["location"]["pointer"] == Json("/values/Texture"));
			const Json wrongType = setup.Request("asset.create",
				ParseAssetMethodJson(R"({"type": "SpriteSheet", "path": "Assets/Sprites/Wrong.spritesheet", "values": {"Texture": "Assets/Sprites/ByPath.spritesheet"}})"));
			CHECK(wrongType["error"]["data"]["errorCode"] == Json("InvalidArgument"));
			CHECK(wrongType["error"]["data"]["location"]["pointer"] == Json("/values/Texture"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Sprites/Wrong.spritesheet").value_or(VfsPath())));
			const Json unchanged = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Sprites/ByPath.spritesheet"})"));
			CHECK(unchanged["values"]["Texture"] == Json(texture));
		}

		// ADR 0028's phase-2 ledger ("Texture compression": sprite, tile and UI art takes None) and
		// Docs/Decisions/0034-m23-contract.md decision 13 and its Landing: asset.create and asset.setProperties of a sprite sheet,
		// the paths the content browser's create list and the inspector's sheet fields take, give the sheet's Texture Compression
		// None in the sheet's own undo step, so a texture a sprite sheet references never cooks as BC blocks; a built-in texture
		// and a texture already at None are left as they are.
		TEST_CASE("AssetMethods: a sprite sheet's texture is stored uncompressed, in the sheet's undo step")
		{
			Test::AutomationFixture setup("AssetSpriteSheetUncompressed");
			for (const std::string_view file : { "Assets/Textures/Hero.png", "Assets/Textures/Tiles.png" })
			{
				const VfsPath path = VfsPath::Create("project", std::string(file)).value_or(VfsPath());
				REQUIRE(setup.GetEditor().CreateProjectDirectory(path.GetParent()).has_value());
				REQUIRE(setup.GetEditor().WriteProjectFile(path, Test::MakeTestPng(16, 16)).has_value());
			}
			CallOrFail(setup, "project.refreshAssets", Json::object());
			const auto compression = [&setup](std::string_view texture)
			{
				const Json settings = CallOrFail(setup, "asset.getImportSettings", Json{ { "asset", std::string(texture) } });
				return JsonReader(settings["settings"]["Compression"]).ReadString().value_or(std::string());
			};
			// The cooked texture's format after an import of its current settings.
			const auto cookedFormat = [&setup](std::string_view texture)
			{
				CallOrFail(setup, "asset.reimport", Json{ { "asset", std::string(texture) } });
				const std::optional<AssetHandle> handle = setup.GetEditor().GetAssets().Resolve(texture);
				REQUIRE(handle.has_value());
				const Result<AssetRef<Asset>> loaded = setup.GetEditor().GetAssets().Load(*handle);
				REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
				const AssetRef<TextureData> data = AssetCast<TextureData>(*loaded);
				REQUIRE(data != nullptr);
				return data->Format;
			};
			// Imported with the defaults, a colour texture is BC7.
			CHECK(compression("Assets/Textures/Hero.png") == "Auto");
			CHECK(cookedFormat("Assets/Textures/Hero.png") == TextureFormat::BC7Srgb);

			// asset.create: the sheet and its texture's Compression None are one undo step.
			const Json frame = ParseAssetMethodJson(R"([{"Name": "Idle", "Rect": {"X": 0, "Y": 0, "Width": 16, "Height": 16}}])");
			const Json created = CallOrFail(setup, "asset.create",
				Json{ { "type", "SpriteSheet" }, { "path", "Assets/Sprites/Hero.spritesheet" }, { "values", Json{ { "Texture", "Assets/Textures/Hero.png" }, { "Frames", frame } } } });
			CHECK(created["undoIndex"] != Json(0));
			CHECK(compression("Assets/Textures/Hero.png") == "None");
			CHECK(cookedFormat("Assets/Textures/Hero.png") == TextureFormat::RGBA8Srgb);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Sprites/Hero.spritesheet").value_or(VfsPath())));
			CHECK(compression("Assets/Textures/Hero.png") == "Auto");
			CallOrFail(setup, "edit.redo", Json::object());
			CHECK(compression("Assets/Textures/Hero.png") == "None");

			// asset.setProperties: a sheet given another texture stores that one uncompressed too, in the edit's one step.
			CHECK(compression("Assets/Textures/Tiles.png") == "Auto");
			const Json patched = CallOrFail(setup, "asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet", "values": {"Texture": "Assets/Textures/Tiles.png"}})"));
			CHECK(patched["undoIndex"] != Json(0));
			CHECK(compression("Assets/Textures/Tiles.png") == "None");
			CHECK(cookedFormat("Assets/Textures/Tiles.png") == TextureFormat::RGBA8Srgb);
			CallOrFail(setup, "edit.undo", Json::object());
			CHECK(compression("Assets/Textures/Tiles.png") == "Auto");
			const Json undone = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet"})"));
			CHECK(undone["values"]["Texture"] == CallOrFail(setup, "asset.info", ParseAssetMethodJson(R"({"asset": "Assets/Textures/Hero.png"})"))["asset"]["id"]);

			// A texture already at None writes nothing more (a patch that changes nothing is no step), and a built-in texture,
			// which is never compressed, is left alone.
			const Json same = CallOrFail(setup, "asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet", "values": {"Texture": "Assets/Textures/Hero.png"}})"));
			CHECK(same["undoIndex"] == Json(0));
			const Json builtin = CallOrFail(setup, "asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Sprites/Hero.spritesheet", "values": {"Texture": "engine://Textures/SpriteSquare"}})"));
			CHECK(builtin["values"]["Texture"] == Json(BuiltinAssetHandles::SpriteSquareTexture.ToString()));
		}

		// Docs/Decisions/0034-m23-contract.md decision 21 and its Landing: a Material's five maps take every spelling of an asset
		// reference in asset.create's and asset.setProperties' values, through the resolver M21 gave a sprite sheet's Texture
		// (MethodRegistry.h convention 13), written to the file as the handle; a reference that names nothing is NotFound, one
		// of another type InvalidArgument, located at the map, and the material is left as it was.
		TEST_CASE("AssetMethods: a Material's maps take a handle, a project path or an engine path")
		{
			Test::AutomationFixture setup("AssetMaterialTextures");
			const VfsPath png = VfsPath::Create("project", "Assets/Textures/Brick.png").value_or(VfsPath());
			REQUIRE(setup.GetEditor().CreateProjectDirectory(png.GetParent()).has_value());
			REQUIRE(setup.GetEditor().WriteProjectFile(png, Test::MakeTestPng(8, 8)).has_value());
			CallOrFail(setup, "project.refreshAssets", Json::object());
			const std::string texture = JsonReader(CallOrFail(setup, "asset.info", Json{ { "asset", "Assets/Textures/Brick.png" } })["asset"]["id"])
											.ReadString()
											.value_or(std::string());
			REQUIRE(texture.size() == 16);

			// Project paths and an engine path, each written as the handle it names; a handle is kept as given.
			const Json created = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Materials/Brick.material",
				"values": {"BaseColorMap": "Assets/Textures/Brick.png", "NormalMap": "engine://Textures/FlatNormal", "OcclusionMap": "Assets/Textures/Brick.png"}})"));
			CHECK(created["undoIndex"] != Json(0));
			const Json properties = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Materials/Brick.material"})"));
			CHECK(properties["values"]["BaseColorMap"] == Json(texture));
			CHECK(properties["values"]["NormalMap"] == Json(BuiltinAssetHandles::FlatNormalTexture.ToString()));
			CHECK(properties["values"]["OcclusionMap"] == Json(texture));
			CHECK(properties["values"]["EmissiveMap"].is_null());
			const Json patched = CallOrFail(setup, "asset.setProperties",
				Json{ { "asset", "Assets/Materials/Brick.material" }, { "values", Json{ { "MetallicRoughnessMap", "Assets/Textures/Brick.png" }, { "EmissiveMap", texture } } } });
			CHECK(patched["values"]["MetallicRoughnessMap"] == Json(texture));
			CHECK(patched["values"]["EmissiveMap"] == Json(texture));

			// A path that names nothing and an asset that is not a texture are refused at the map, changing nothing.
			const Json missing = setup.Request("asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Materials/Brick.material", "values": {"BaseColorMap": "Assets/Textures/Missing.png"}})"));
			CHECK(missing["error"]["data"]["errorCode"] == Json("NotFound"));
			CHECK(missing["error"]["data"]["location"]["pointer"] == Json("/values/BaseColorMap"));
			const Json wrongType = setup.Request("asset.create",
				ParseAssetMethodJson(R"({"type": "Material", "path": "Assets/Materials/Wrong.material", "values": {"EmissiveMap": "Assets/Materials/Brick.material"}})"));
			CHECK(wrongType["error"]["data"]["errorCode"] == Json("InvalidArgument"));
			CHECK(wrongType["error"]["data"]["location"]["pointer"] == Json("/values/EmissiveMap"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Materials/Wrong.material").value_or(VfsPath())));
			const Json unchanged = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Materials/Brick.material"})"));
			CHECK(unchanged["values"]["BaseColorMap"] == Json(texture));
		}

		// M21 (Docs/Decisions/0032-m21-contract.md decision 23): tilemaps through asset.create, asset.getProperties and
		// asset.setProperties, checked by ValidateTilemap; a palette entry's Sheet takes every spelling of an asset reference,
		// written as the handle, and the palette's sheets are the tilemap's dependencies.
		TEST_CASE("AssetMethods: a tilemap is created over the defaults and patched, its palette's sheets by any reference")
		{
			Test::AutomationFixture setup("AssetTilemap");
			const Json sheetCreated = CallOrFail(setup, "asset.create",
				ParseAssetMethodJson(R"({"type": "SpriteSheet", "path": "Assets/Sprites/Tiles.spritesheet", "values": {"Frames": [{"Rect": {"Width": 8, "Height": 8}}]}})"));
			const std::string sheet = JsonReader(sheetCreated["asset"]["id"]).ReadString().value_or(std::string());
			REQUIRE(sheet.size() == 16);

			// Without values: an empty map of unit cells in 16-cell chunks, every field written.
			const Json empty = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Tilemap", "path": "Assets/Tilemaps/Empty.tilemap"})"));
			CHECK(empty["asset"]["type"] == Json("Tilemap"));
			const Result<std::string> emptyText = setup.GetEditor().GetVfs().ReadText(VfsPath::Create("project", "Assets/Tilemaps/Empty.tilemap").value_or(VfsPath()));
			REQUIRE_MESSAGE(emptyText.has_value(), emptyText.error().ToString());
			CHECK(*emptyText == "{\n\t\"Format\": \"Tilemap\",\n\t\"Version\": 1,\n\t\"CellSize\": [1, 1],\n\t\"ChunkSize\": 16,\n\t\"Palette\": [],\n\t\"Chunks\": []\n}\n");

			// A palette entry's Sheet by project path, written as the handle; the sheet is the tilemap's dependency.
			const Json created = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Tilemap", "path": "Assets/Tilemaps/Level.tilemap",
				"values": {"ChunkSize": 2, "Palette": [{"Sheet": "Assets/Sprites/Tiles.spritesheet", "Frame": 0}], "Chunks": [{"X": 0, "Y": 0, "Tiles": [1, 0, 0, 1]}]}})"));
			CHECK(created["undoIndex"] != Json(0));
			CallOrFail(setup, "asset.reimport", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap"})"));
			const Json info = CallOrFail(setup, "asset.info", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap"})"));
			CHECK(info["importer"] == Json("Tilemap"));
			REQUIRE(info["dependencies"].size() == 1);
			CHECK(info["dependencies"][0]["id"] == Json(sheet));
			CHECK(info["diagnostics"].empty());
			const Json properties = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap"})"));
			CHECK(properties["values"]["Palette"][0]["Sheet"] == Json(sheet));
			CHECK(properties["values"]["Palette"][0]["Solid"] == Json(true));
			CHECK(properties["values"]["Chunks"][0]["Tiles"] == Json::array({ 1, 0, 0, 1 }));

			// A patch is one undo step; an array (the palette) is replaced whole.
			const Json patched = CallOrFail(setup, "asset.setProperties",
				Json{ { "asset", "Assets/Tilemaps/Level.tilemap" }, { "values", Json{ { "CellSize", Json::array({ 2, 2 }) }, { "Palette", Json::array({ Json{ { "Sheet", sheet }, { "Frame", 0 }, { "Solid", false } } }) } } } });
			CHECK(patched["values"]["CellSize"] == Json::array({ 2, 2 }));
			CHECK(patched["values"]["Palette"][0]["Solid"] == Json(false));
			CHECK(patched["values"]["Chunks"].size() == 1);
			CallOrFail(setup, "edit.undo", Json::object());
			const Json undone = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap"})"));
			CHECK(undone["values"]["CellSize"] == Json::array({ 1, 1 }));

			// The tilemap's rules, located under /values, by a create and by a patch, which leaves the file as it was.
			const Json beyond = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Tilemap", "path": "Assets/Tilemaps/Bad.tilemap",
				"values": {"ChunkSize": 1, "Palette": [{"Sheet": null}], "Chunks": [{"X": 0, "Y": 0, "Tiles": [2]}]}})"));
			CHECK(beyond["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(beyond["error"]["data"]["issues"][0]["pointer"] == Json("/values/Chunks/0/Tiles/0"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Tilemaps/Bad.tilemap").value_or(VfsPath())));
			const Json chunkSize = setup.Request("asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap", "values": {"ChunkSize": 3}})"));
			CHECK(chunkSize["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(chunkSize["error"]["data"]["issues"][0]["pointer"] == Json("/values/ChunkSize"));
			const Json unchanged = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap"})"));
			CHECK(unchanged["values"]["ChunkSize"] == Json(2));

			// A Sheet that names nothing is NotFound, one of another type InvalidArgument, each at its pointer, changing nothing.
			const Json missing = setup.Request("asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap", "values": {"Palette": [{"Sheet": "Assets/Sprites/Missing.spritesheet"}]}})"));
			CHECK(missing["error"]["data"]["errorCode"] == Json("NotFound"));
			CHECK(missing["error"]["data"]["location"]["pointer"] == Json("/values/Palette/0/Sheet"));
			const Json wrongType = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Tilemap", "path": "Assets/Tilemaps/Wrong.tilemap",
				"values": {"Palette": [{"Sheet": null}, {"Sheet": "Assets/Tilemaps/Level.tilemap"}]}})"));
			CHECK(wrongType["error"]["data"]["errorCode"] == Json("InvalidArgument"));
			CHECK(wrongType["error"]["data"]["location"]["pointer"] == Json("/values/Palette/1/Sheet"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Tilemaps/Wrong.tilemap").value_or(VfsPath())));
		}

		// Decision 23 (W21.2's review): asset.setProperties changes a painted tilemap's chunk size alone, as the inspector's
		// ChunkSize field submits it, by laying the cells in chunks of the new size: every cell keeps its value, the chunks are
		// canonical (sorted by (Y, X), none empty), and the edit is one undo step. A chunk size whose chunks would store more than
		// MaxTilemapCells cells, or a palette too short for the cells, is refused and changes nothing.
		TEST_CASE("AssetMethods: a tilemap's new ChunkSize keeps its painted cells, laid in chunks of that size")
		{
			Test::AutomationFixture setup("AssetTilemapChunkSize");
			EditorContext& editor = setup.GetEditor();
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Tilemap", "path": "Assets/Tilemaps/Level.tilemap",
				"values": {"ChunkSize": 2, "Palette": [{"Sheet": null, "Frame": 0}, {"Sheet": null, "Frame": 1, "Solid": false}]}})"));
			// Cells on both sides of the origin, in chunks of every size apart from 64, which holds all six.
			const std::vector<std::pair<glm::ivec2, uint32_t>> painted = { { glm::ivec2(-3, -1), 1u }, { glm::ivec2(-1, 2), 2u }, { glm::ivec2(0, 0), 1u },
				{ glm::ivec2(1, 0), 2u }, { glm::ivec2(5, -4), 1u }, { glm::ivec2(6, 7), 2u } };
			Json cells = Json::array();
			for (const auto& [cell, tile] : painted)
				cells.push_back(Json{ { "x", cell.x }, { "y", cell.y }, { "tile", tile } });
			CallOrFail(setup, "tilemap.paint", Json{ { "tilemap", "Assets/Tilemaps/Level.tilemap" }, { "cells", cells } });
			const VfsPath file = VfsPath::Create("project", "Assets/Tilemaps/Level.tilemap").value_or(VfsPath());
			const auto read = [&editor, &file]()
			{
				const Result<std::string> text = editor.GetVfs().ReadText(file);
				REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
				TilemapLoadReport report;
				Result<TilemapData> tilemap = TilemapFromText(*text, editor.GetTypeRegistry(), report, true);
				REQUIRE_MESSAGE(tilemap.has_value(), tilemap.error().ToString());
				return std::move(*tilemap);
			};
			// The tilemap holds exactly the painted cells, in the chunks of `chunkSize` that hold them, sorted by (Y, X).
			const auto checkCells = [&read, &painted](uint32_t chunkSize)
			{
				CAPTURE(chunkSize);
				const TilemapData tilemap = read();
				CHECK(tilemap.ChunkSize == chunkSize);
				std::vector<std::pair<int32_t, int32_t>> expectedChunks;
				for (const auto& [cell, tile] : painted)
				{
					CAPTURE(cell.x);
					CAPTURE(cell.y);
					CHECK(GetTilemapCell(tilemap, cell) == tile);
					const glm::ivec2 chunk = GetTilemapChunkCoordinate(cell, chunkSize);
					expectedChunks.emplace_back(chunk.y, chunk.x);
				}
				std::ranges::sort(expectedChunks);
				const auto duplicates = std::ranges::unique(expectedChunks);
				expectedChunks.erase(duplicates.begin(), duplicates.end());
				std::vector<std::pair<int32_t, int32_t>> chunks;
				size_t stored = 0;
				for (const TilemapChunk& chunk : tilemap.Chunks)
				{
					chunks.emplace_back(chunk.Y, chunk.X);
					stored += static_cast<size_t>(std::ranges::count_if(chunk.Tiles, [](uint32_t value)
					{
						return value != 0;
					}));
				}
				CHECK(chunks == expectedChunks);
				CHECK(stored == painted.size());
			};
			checkCells(2);

			// Larger chunks merge cells of several, smaller ones split them; null is the default chunk size.
			const Json merged = CallOrFail(setup, "asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap", "values": {"ChunkSize": 4}})"));
			CHECK(merged["values"]["ChunkSize"] == Json(4));
			CHECK(merged["undoIndex"] != Json(0));
			checkCells(4);
			CallOrFail(setup, "edit.undo", Json::object());
			checkCells(2);
			CallOrFail(setup, "asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap", "values": {"ChunkSize": 1}})"));
			checkCells(1);
			CallOrFail(setup, "asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap", "values": {"ChunkSize": null}})"));
			checkCells(DefaultTilemapChunkSize);

			// A palette too short for the cells is refused at the cells, and nothing changes.
			const std::string before = editor.GetVfs().ReadText(file).value_or(std::string());
			const Json shortPalette = setup.Request("asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Level.tilemap", "values": {"ChunkSize": 8, "Palette": [{"Sheet": null}]}})"));
			CHECK(shortPalette["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(editor.GetVfs().ReadText(file).value_or(std::string()) == before);

			// 1,025 cells 64 apart in chunks of 1 lie in 1,025 chunks of 64 x 64 cells: more than MaxTilemapCells, refused.
			CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Tilemap", "path": "Assets/Tilemaps/Sparse.tilemap",
				"values": {"ChunkSize": 1, "Palette": [{"Sheet": null}]}})"));
			Json sparse = Json::array();
			for (int32_t index = 0; index < 1025; ++index)
				sparse.push_back(Json{ { "x", 64 * index }, { "y", 0 }, { "tile", 1 } });
			static_assert(uint64_t{ 1025 } * MaxTilemapChunkSize * MaxTilemapChunkSize > MaxTilemapCells);
			CallOrFail(setup, "tilemap.paint", Json{ { "tilemap", "Assets/Tilemaps/Sparse.tilemap" }, { "cells", sparse } });
			const VfsPath sparseFile = VfsPath::Create("project", "Assets/Tilemaps/Sparse.tilemap").value_or(VfsPath());
			const std::string sparseBefore = editor.GetVfs().ReadText(sparseFile).value_or(std::string());
			const Json tooLarge = setup.Request("asset.setProperties", ParseAssetMethodJson(R"({"asset": "Assets/Tilemaps/Sparse.tilemap", "values": {"ChunkSize": 64}})"));
			CHECK(tooLarge["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(tooLarge["error"]["data"]["issues"][0]["pointer"] == Json("/values/ChunkSize"));
			CHECK(editor.GetVfs().ReadText(sparseFile).value_or(std::string()) == sparseBefore);
		}

		// M22 (Docs/Decisions/0033-m22-contract.md decision 10): string tables through asset.create, asset.getProperties and
		// asset.setProperties, checked by ValidateStringTable; a table imports with no dependency and loads as a StringTable.
		TEST_CASE("AssetMethods: a string table is created over the defaults and patched, its rules refused at the offending value")
		{
			Test::AutomationFixture setup("AssetStringTable");

			// Without values: the locale en and no entries, every field written.
			const Json empty = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "StringTable", "path": "Assets/Text/Empty.stringtable"})"));
			CHECK(empty["asset"]["type"] == Json("StringTable"));
			const Result<std::string> emptyText = setup.GetEditor().GetVfs().ReadText(VfsPath::Create("project", "Assets/Text/Empty.stringtable").value_or(VfsPath()));
			REQUIRE_MESSAGE(emptyText.has_value(), emptyText.error().ToString());
			CHECK(*emptyText == "{\n\t\"Format\": \"StringTable\",\n\t\"Version\": 1,\n\t\"Locales\": [\"en\"],\n\t\"Entries\": []\n}\n");

			const Json created = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "StringTable", "path": "Assets/Text/Menu.stringtable",
				"values": {"Locales": ["en", "fr"], "Entries": [{"Key": "Menu.Start", "Values": {"en": "Start", "fr": "Commencer"}}]}})"));
			CHECK(created["undoIndex"] != Json(0));
			CallOrFail(setup, "asset.reimport", ParseAssetMethodJson(R"({"asset": "Assets/Text/Menu.stringtable"})"));
			const Json info = CallOrFail(setup, "asset.info", ParseAssetMethodJson(R"({"asset": "Assets/Text/Menu.stringtable"})"));
			CHECK(info["importer"] == Json("StringTable"));
			CHECK(info["dependencies"].empty());
			CHECK(info["diagnostics"].empty());
			const Json properties = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Text/Menu.stringtable"})"));
			CHECK(properties["values"]["Locales"] == Json::array({ "en", "fr" }));
			CHECK(properties["values"]["Entries"][0]["Values"]["fr"] == Json("Commencer"));

			// A repeated key is refused at the later entry's Key, by a create and by a patch, which leaves the file as it was.
			const Json repeated = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "StringTable", "path": "Assets/Text/Bad.stringtable",
				"values": {"Entries": [{"Key": "A", "Values": {"en": "a"}}, {"Key": "A", "Values": {"en": "b"}}]}})"));
			CHECK(repeated["error"]["code"] == Json(-32003));
			CHECK(repeated["error"]["data"]["errorCode"] == Json("Validation"));
			CHECK(repeated["error"]["data"]["issues"][0]["pointer"] == Json("/values/Entries/1/Key"));
			CHECK_FALSE(setup.GetEditor().GetVfs().Exists(VfsPath::Create("project", "Assets/Text/Bad.stringtable").value_or(VfsPath())));
			const Json unknownLocale = setup.Request("asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Text/Menu.stringtable", "values": {"Locales": ["en"]}})"));
			CHECK(unknownLocale["error"]["code"] == Json(-32003));
			CHECK(unknownLocale["error"]["data"]["issues"][0]["pointer"] == Json("/values/Entries/0/Values/fr"));
			const Json unchanged = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Text/Menu.stringtable"})"));
			CHECK(unchanged["values"]["Locales"] == Json::array({ "en", "fr" }));

			// A patch replaces an array whole and is one undo step.
			const Json patched = CallOrFail(setup, "asset.setProperties",
				ParseAssetMethodJson(R"({"asset": "Assets/Text/Menu.stringtable", "values": {"Locales": ["en", "fr", "de"]}})"));
			CHECK(patched["values"]["Locales"] == Json::array({ "en", "fr", "de" }));
			CallOrFail(setup, "edit.undo", Json::object());
			const Json undone = CallOrFail(setup, "asset.getProperties", ParseAssetMethodJson(R"({"asset": "Assets/Text/Menu.stringtable"})"));
			CHECK(undone["values"]["Locales"] == Json::array({ "en", "fr" }));

			const Json header = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "StringTable", "path": "Assets/Text/Bad.stringtable",
				"values": {"Version": 1}})"));
			CHECK(header["error"]["code"] == Json(-32602));
		}

		// M26 (Docs/Decisions/0037-m26-contract.md decision 20): asset.create {type: Heightfield} writes a flat 129 x 129
		// heightfield source that imports, with no dependency, as a Heightfield; it takes no values and undoes.
		TEST_CASE("AssetMethods: a heightfield is created flat at 129 samples a side, takes no values and undoes")
		{
			Test::AutomationFixture setup("AssetHeightfield");
			EditorContext& editor = setup.GetEditor();

			const Json created = CallOrFail(setup, "asset.create", ParseAssetMethodJson(R"({"type": "Heightfield", "path": "Assets/Terrain/Ground.heightfield"})"));
			CHECK(created["asset"]["type"] == Json("Heightfield"));
			CHECK(created["path"] == Json("Assets/Terrain/Ground.heightfield"));
			CHECK(created["undoIndex"] != Json(0));
			const VfsPath file = VfsPath::Create("project", "Assets/Terrain/Ground.heightfield").value_or(VfsPath());
			const Result<Buffer> source = editor.GetVfs().ReadFile(file);
			REQUIRE_MESSAGE(source.has_value(), source.error().ToString());
			CHECK(*source == WriteHeightfieldSource(MakeFlatHeightfield(129)));
			const Json info = CallOrFail(setup, "asset.info", ParseAssetMethodJson(R"({"asset": "Assets/Terrain/Ground.heightfield"})"));
			CHECK(info["importer"] == Json("Heightfield"));
			CHECK(info["dependencies"].empty());
			CHECK(info["diagnostics"].empty());
			const std::optional<AssetHandle> handle = editor.GetAssets().Resolve("Assets/Terrain/Ground.heightfield");
			REQUIRE(handle.has_value());
			const Result<AssetRef<Asset>> loaded = editor.GetAssets().Load(*handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<HeightfieldData> heightfield = AssetCast<HeightfieldData>(*loaded);
			REQUIRE(heightfield != nullptr);
			CHECK(heightfield->Resolution == 129);

			// A heightfield takes no values: its samples come from terrain.importHeightmap and terrain.edit.
			const Json values = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Heightfield", "path": "Assets/Terrain/Hill.heightfield",
				"values": {"Resolution": 33}})"));
			CHECK(values["error"]["data"]["errorCode"] == Json("InvalidArgument"));
			CHECK_FALSE(editor.GetVfs().Exists(VfsPath::Create("project", "Assets/Terrain/Hill.heightfield").value_or(VfsPath())));
			const Json extension = setup.Request("asset.create", ParseAssetMethodJson(R"({"type": "Heightfield", "path": "Assets/Terrain/Hill.raw"})"));
			CHECK(extension.contains("error"));

			CallOrFail(setup, "edit.undo", Json::object());
			CHECK_FALSE(editor.GetVfs().Exists(file));
		}
	}

}
