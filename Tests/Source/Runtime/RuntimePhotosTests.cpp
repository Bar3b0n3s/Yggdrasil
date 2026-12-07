#include "TestsPCH.h"

#include "Runtime/RuntimePhotos.h"

#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Jobs/MainThreadQueue.h"
#include "Engine/Graphics/GraphicsSpecification.h"

#include <filesystem>
#include <string>

// The Runtime's photo album (Runtime/RuntimePhotos.h; Docs/Decisions/0081-m60-photo-mode.md decision 3C; the W60.1 review's
// finding 7): every outcome of a Runtime session's folder choice, so a replay that wrote photos into the player's folder
// fails a case (photos never move a hash, so no replay would).

namespace Engine {

	TEST_SUITE("Runtime")
	{
		TEST_CASE("RuntimeApp: a windowed live run and a test run's suites write below user://Photos, and a replay, a plain headless run and --renderer none read Unavailable")
		{
			const std::filesystem::path root = std::filesystem::path("UserData") / "Game";
			MainThreadQueue queue;
			JobSystem pool(0, queue);
			JobSystem* const jobs = &pool;
			const PhotoAlbumSpecification live = MakeRuntimePhotoAlbum(RendererMode::Vulkan, false, false, false, root, jobs);
			CHECK(live.Folder == root / "Photos");
			CHECK(live.UnavailableReason.empty());
			CHECK(live.Jobs == jobs);
			// A test run's suites, windowed or headless (--feature-test), write below the testing root they are given.
			for (const bool headless : { false, true })
			{
				const PhotoAlbumSpecification suite = MakeRuntimePhotoAlbum(RendererMode::Vulkan, headless, true, false, root, jobs);
				CHECK(suite.Folder == root / "Photos");
			}
			// A replay (--replay, or a test run's replay sessions) takes none, windowed or not, suite or not.
			for (const bool headless : { false, true })
			{
				const PhotoAlbumSpecification replay = MakeRuntimePhotoAlbum(RendererMode::Vulkan, headless, false, true, root, jobs);
				CHECK(replay.Folder.empty());
				CHECK(replay.UnavailableReason == "a replay takes no photos");
				CHECK(replay.Jobs == nullptr);
			}
			const PhotoAlbumSpecification headless = MakeRuntimePhotoAlbum(RendererMode::Vulkan, true, false, false, root, jobs);
			CHECK(headless.Folder.empty());
			CHECK(headless.UnavailableReason == "a headless run writes no user data, so it takes no photos");
			// --renderer none wins over every other outcome.
			for (const bool suite : { false, true })
			{
				for (const bool replay : { false, true })
				{
					const PhotoAlbumSpecification none = MakeRuntimePhotoAlbum(RendererMode::None, false, suite, replay, root, jobs);
					CHECK(none.Folder.empty());
					CHECK(none.UnavailableReason == "the game renders nothing (--renderer none), so it takes no photos");
				}
			}
		}
	}

}
