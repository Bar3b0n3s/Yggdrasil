#pragma once

#include "Engine/Graphics/GraphicsSpecification.h"
#include "Engine/Session/PhotoAlbumSpecification.h"

#include <filesystem>

// The Runtime's photo album (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3C; the W60.1 review's finding 7): which
// folder a Runtime play session's photos go to, a pure inline function of RuntimeCore that RuntimeApp's PrepareSession calls
// and the unit tests compile, so each of its outcomes is tested without a window or a device (inline, so the Tests project
// needs no RuntimeCore source of its own, unlike RuntimeCursor.cpp).

namespace Engine {

	class JobSystem;

	// The album of a Runtime session: Unavailable for `--renderer none` (`renderer` None, which wins over the rest: the game
	// captures nothing), for a replay (`--replay`, a test run's replays: "a replay takes no photos") and for a headless run that
	// is no test run's suite (it writes no user data); otherwise `userDataRoot / "Photos"` (user://Photos: a windowed live run,
	// and a test run's suites, whose root is the testing root) with `jobs` (borrowed). Pure.
	[[nodiscard]] inline PhotoAlbumSpecification MakeRuntimePhotoAlbum(RendererMode renderer, bool headless, bool suite, bool replay,
		const std::filesystem::path& userDataRoot, JobSystem* jobs)
	{
		if (renderer == RendererMode::None)
			return { .UnavailableReason = "the game renders nothing (--renderer none), so it takes no photos" };
		if (replay)
			return { .UnavailableReason = "a replay takes no photos" };
		if (!suite && headless)
			return { .UnavailableReason = "a headless run writes no user data, so it takes no photos" };
		return { .Folder = userDataRoot / "Photos", .Jobs = jobs };
	}

}
