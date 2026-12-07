#pragma once

#include <filesystem>
#include <string>

// The light half of Session/PhotoAlbum.h (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3B; the W60.1 review's
// follow-up 1): what PlaySessionSpecification holds, so Session/PlaySession.h names the album without including the album's
// header and the Graphics image it carries (and NVRHI behind it).

namespace Engine {

	class JobSystem;

	// Where a session's photos go (PlaySessionSpecification::Photos): a native folder (the Runtime's user://Photos, editor
	// play's <project>/Library/Photos; never a VFS path, whose dry-run overlay would swallow a job's write), or none.
	struct PhotoAlbumSpecification
	{
		// Empty: the album is unavailable, and UnavailableReason says why ("a replay takes no photos").
		std::filesystem::path Folder{};
		std::string UnavailableReason{};
		// Borrowed, outliving the album: the pool that encodes, writes and loads; null runs them on the calling thread.
		JobSystem* Jobs = nullptr;
	};

}
