#pragma once

#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"

#include <cstdint>
#include <string>
#include <string_view>

// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3A): the photos scripts take (Photos.Take) and the states a play
// session's album reports for them (Photos.GetStatus), shared by the Photos module (Scripting/Bindings/Photos.cpp), its
// host's photo members (IScriptHost::RequestPhoto to ListPhotos) and the play session's album (Session/PhotoAlbum.h). A
// photo is presentation: its request, its state and its image never reach the state hash or a recording.

namespace Engine {

	// Photos.GetStatus's PhotoStatus: Pending from the request until its image is written; Saved once it is (or for a photo
	// the album's folder holds); Failed with a reason (the queue or the folder was full, the name differs from a saved
	// photo's only in letter case, the capture or the write failed); Unavailable with a reason for every name of a session
	// that takes no photos (a replay, no renderer, a plain headless Runtime, a read-only editor).
	enum class PhotoStatus : uint8_t
	{
		Pending,
		Saved,
		Failed,
		Unavailable
	};

	// "Pending", "Saved", "Failed" or "Unavailable".
	[[nodiscard]] std::string_view PhotoStatusToString(PhotoStatus status);

	// One Photos.Take, its arguments checked by the module (CheckPhotoRequest).
	struct PhotoRequest
	{
		std::string Name{}; // IsValidPhotoName: the file <Name>.png in the album's folder, replaced when present
		// The photo's size in pixels, each side 0 or MinPhotoDimension to MaxPhotoDimension (ScriptLimits.h): both 0 take the
		// session's view size; one 0 follows the other by the view's aspect (ComputePhotoSize, Session/PhotoAlbum.h).
		uint32_t Width = 0;
		uint32_t Height = 0;
		bool Ui = false; // draw the Screen canvases; World canvases are drawn either way
		UUID Camera{};   // a camera entity of the session's scene; the invalid id: its primary camera
	};

	// A photo's state (Photos.GetStatus): its status, and why for Failed and Unavailable (empty otherwise).
	struct PhotoState
	{
		PhotoStatus Status = PhotoStatus::Pending;
		std::string Reason{};

		bool operator==(const PhotoState&) const = default;
	};

	// Whether `name` is a photo's name: 1 to MaxPhotoNameBytes bytes, each an ASCII letter, digit, underscore or hyphen.
	[[nodiscard]] bool IsValidPhotoName(std::string_view name);
	// IsValidPhotoName as a Status: InvalidArgument naming the rule the name breaks.
	[[nodiscard]] Status ValidatePhotoName(std::string_view name);
	// The module's argument checks of a request (the name, and each side 0 or within MinPhotoDimension to
	// MaxPhotoDimension); the camera is the module's to check against the scene. InvalidArgument naming the first violation.
	[[nodiscard]] Status CheckPhotoRequest(const PhotoRequest& request);

}
