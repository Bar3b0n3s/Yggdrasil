#include "TestsPCH.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Project/ProjectManager.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Session/PhotoAlbum.h"
#include "Engine/Session/PlaySession.h"
#include "Support/AutomationTestClient.h"
#include "Support/EditorTestFixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3C): editor play's photo albums. The editor's capture is a stand-in
// that returns a plain image (EditorApp sets the viewport capture's in a rendering editor), so the folders' rules run without
// a GPU.

namespace Engine {

	namespace {

		Json CallPhotoHost(Test::AutomationFixture& fixture, std::string_view method, const Json& params = Json::object())
		{
			auto result = fixture.Call(method, params);
			REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error().ToString()));
			return std::move(*result);
		}

		// A capture that renders nothing: a plain image of the requested size.
		void SetPlainPhotoCapture(EditorPlayController& play)
		{
			play.SetPhotoCapture([](const RenderSnapshot&, uint32_t width, uint32_t height)
			{
				return CreateImage(width, height, nvrhi::Format::RGBA8_UNORM);
			});
		}

	}

	TEST_SUITE("EditorCore")
	{
		TEST_CASE("EditorPlayController: live play and a test run's suites save photos below Library/Photos, and a replay, a read-only editor and an editor without a renderer read Unavailable")
		{
			Test::AutomationFixture fixture("EditorPhotos");
			EditorContext& editor = fixture.GetEditor();
			EditorPlayController& play = editor.GetPlay();
			const std::filesystem::path photos = editor.GetProject().GetRoot() / "Library" / "Photos";
			CallPhotoHost(fixture, "scene.save");

			// An editor without a renderer sets no capture: every session's photos are unavailable.
			CallPhotoHost(fixture, "play.start", Json{ { "lockstep", true } });
			REQUIRE(play.GetSession() != nullptr);
			CHECK_FALSE(play.GetSession()->GetPhotos().IsAvailable());
			CHECK(play.GetSession()->GetPhotos().GetUnavailableReason().contains("renders nothing"));
			CallPhotoHost(fixture, "play.stop");

			// Live play (lockstep included) writes below Library/Photos; ending the session waits for its writes.
			SetPlainPhotoCapture(play);
			CallPhotoHost(fixture, "play.start", Json{ { "lockstep", true } });
			CHECK(play.GetSession()->GetPhotos().GetFolder() == photos);
			CallPhotoHost(fixture, "script.eval", Json{ { "context", "play" }, { "code", R"(Photos.Take("Live", { Width = 32, Height = 16 }))" } });
			CallPhotoHost(fixture, "play.step", Json{ { "ticks", 1 }, { "render", "none" } });
			CallPhotoHost(fixture, "play.stop");
			const Result<Image> live = ReadPng(photos / "Live.png");
			REQUIRE(live.has_value());
			CHECK(live->Width == 32);
			CHECK(live->Height == 16);

			// A recording takes photos as live play does; its replay takes none.
			CallPhotoHost(fixture, "input.record", Json{ { "action", "start" } });
			CHECK(play.GetSession()->GetPhotos().GetFolder() == photos);
			const auto header = play.DescribeReplayHeader();
			REQUIRE(header.has_value());
			CallPhotoHost(fixture, "play.step", Json{ { "ticks", 1 }, { "render", "none" } });
			CallPhotoHost(fixture, "input.record", Json{ { "action", "stop" }, { "path", "Assets/Tests/Photos.replay" } });
			CallPhotoHost(fixture, "play.stop");
			REQUIRE(play.StartReplay(*header, NoClient).has_value());
			CHECK_FALSE(play.GetSession()->GetPhotos().IsAvailable());
			CHECK(play.GetSession()->GetPhotos().GetUnavailableReason() == "a replay takes no photos");
			REQUIRE(play.Stop().has_value());

			// A test run's suite writes there too, so the run's next session finds its photo.
			CallPhotoHost(fixture, "script.write", Json{ { "path", "Assets/Tests/Album.test.luau" }, { "source", "return Test.Suite('Album', function() Test.Case('takes', function() Photos.Take('Suite', { Width = 16, Height = 16 }) "
																												 "Test.WaitTicks(2) Test.Expect(Photos.GetStatus('Suite') ~= 'Unavailable') end) end)" } });
			CallPhotoHost(fixture, "project.setSettings",
				Json{ { "patch", Json{ { "Testing", Json{ { "Suites", Json::array({ Json{ { "Script", "Assets/Tests/Album.test.luau" }, { "Modes", Json::array({ "Editor" }) } } }) } } } } } });
			// The W60.1 review's finding 5: the run passes, so the test case's frame-paced Photos.GetStatus answered.
			const Json run = CallPhotoHost(fixture, "test.run", Json::object());
			CHECK_MESSAGE(run["passed"] == Json(true), run.dump());
			CHECK(FileSystem::Exists(photos / "Suite.png"));

			// A read-only editor writes nothing to the project: its sessions take no photos.
			Test::EditorTestFixture shared("EditorPhotosReadOnly");
			EditorContext& reader = shared.GetEditor();
			shared.CreateAndOpenProject("Shared");
			shared.CreateAndOpenScene();
			const std::filesystem::path projectFile = reader.GetProject().GetProjectFile();
			REQUIRE(reader.CloseProject().has_value());
			Result<Scope<LoadedProject>> project = ProjectManager::OpenProject(projectFile,
				{ .ReadOnly = true, .ReadOnlyCacheDirectory = shared.GetDirectory() / "ReadOnlyCache" }, reader.GetTypeRegistry());
			REQUIRE_MESSAGE(project.has_value(), project.error().ToString());
			REQUIRE(reader.OpenProject(std::move(*project)).has_value());
			REQUIRE(reader.IsReadOnly());
			SetPlainPhotoCapture(reader.GetPlay());
			REQUIRE(reader.GetPlay().Start(PlayStartOptions{ .Lockstep = true, .ScenePath = "Assets/Scenes/Main.scene" }).has_value());
			REQUIRE(reader.GetPlay().GetSession() != nullptr);
			CHECK_FALSE(reader.GetPlay().GetSession()->GetPhotos().IsAvailable());
			CHECK(reader.GetPlay().GetSession()->GetPhotos().GetUnavailableReason().contains("read-only"));
			REQUIRE(reader.GetPlay().Stop().has_value());
			CHECK_FALSE(FileSystem::Exists(projectFile.parent_path() / "Library" / "Photos"));
		}
	}

}
