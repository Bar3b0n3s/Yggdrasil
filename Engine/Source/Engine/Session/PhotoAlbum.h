#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scripting/PhotoTypes.h"
#include "Engine/Session/PhotoAlbumSpecification.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// A play session's photo album (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3B): the photos its scripts take
// (Photos.Take, Scripting/PhotoTypes.h) and the images its UI shows (UiRawImage:SetPresentationImage).
//   - Taking. Request queues a checked request as Pending, at most MaxPendingPhotos waiting (ScriptLimits.h); one past them,
//     one that would put more than MaxPhotosPerFolder photos in the folder, and one whose name differs from a saved or
//     pending photo's only in letter case read Failed with the reason, on every platform.
//   - Serving. At the end of each frame phase the session hands the oldest waiting request to its host's capture
//     (ServeNext, IPlaySessionHost::CapturePhoto): one photo a frame. A captured image goes at once into the shown images
//     (MakeShownPhoto), and a job (the specification's JobSystem; the calling thread without one) encodes it as a PNG and
//     writes <Folder>/<name>.png atomically, creating the folder on the first write; BeginFrame, at the next frame phase's
//     start, collects the write: Saved, or Failed with its error. A failed capture reads Failed with its error.
//   - The folder index lists the folder's *.png files with valid names once, at the album's first use, and follows the
//     album's own writes and deletes; Delete removes a photo's file and its shown image.
//   - Showing. ResolveShown gives each element that shows a photo its image: one in memory (a capture, or a load), else a
//     job loads it from the folder (at most MaxPhotoFileBytes, each side at most MaxPhotoDimension by its header, decoded,
//     downscaled to MaxShownPhotoDimension a side). Until then, and for a missing or unreadable photo, the element has
//     none and draws as authored. At most MaxShownPhotos images (and MaxShownPhotoBytes, which 64 images of 1024 x 1024
//     reach exactly) are kept: an image no element has shown for MaxShownPhotoIdleFrames frame phases is released, the
//     least recently shown first past the caps; a load waits while every kept image was shown this frame phase.
//   - Unavailable. An album without a folder takes no photo and shows none: every valid name reads Unavailable with the
//     specification's reason.
// Presentation only: nothing here reaches the state hash, a recording or the fixed step (the Photos module reads the album
// only in frame-paced calls). Main thread; the jobs touch only their own copies.

namespace Engine {

	struct TextureData;

	// A host's capture of one photo (IPlaySessionHost::CapturePhoto): the image, and how long the host took (stats.get's
	// photos.lastCaptureMilliseconds; the session reads no clock).
	struct PhotoCapture
	{
		Image Pixels{};
		double Milliseconds = 0.0;
	};

	// stats.get's photos: the requests waiting for a capture or a write, the images kept to show and their bytes, and the
	// last capture's time.
	struct PhotoAlbumStats
	{
		uint64_t Pending = 0;
		uint64_t Shown = 0;
		uint64_t ShownBytes = 0;
		double LastCaptureMilliseconds = 0.0;
		// The W60.1 review's follow-up 2: the request states the album keeps (Pending and Failed ones; a Saved photo the
		// folder holds is answered by its index), at most MaxKeptPhotoStates besides the Pending ones.
		uint64_t KeptStates = 0;
	};

	// The size of a photo of `width` x `height` (PhotoRequest's: each 0 or in [MinPhotoDimension, MaxPhotoDimension]) for a
	// session's view of `viewSize` (both >= 1): both 0 take the view's size; one 0 follows the other by the view's aspect,
	// rounded to the nearest pixel; each side is then clamped to [MinPhotoDimension, MaxPhotoDimension]. Pure.
	[[nodiscard]] glm::uvec2 ComputePhotoSize(uint32_t width, uint32_t height, glm::uvec2 viewSize);

	// The extraction a photo renders (IPlaySessionHost::CapturePhoto's request): `request`'s camera (Primary, or Entity for a
	// valid Camera), its size (ComputePhotoSize of the session's view), the project's quality, sorting and render layers, and
	// ScreenUi = request.Ui. The session's ExtractView fills the alpha, the time and the UI's presentation. M68
	// (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3J): no PreviousOrigin or Origin, so a photo is its own
	// extraction at its own camera's render origin. Pure.
	[[nodiscard]] RenderExtractionRequest MakePhotoExtractionRequest(const PhotoRequest& request, glm::uvec2 viewSize, const ProjectSettings& project);

	// A shown image of `image` (a capture or a decoded PNG, display-encoded): downscaled to at most MaxShownPhotoDimension a
	// side (DownscaleImage), as one RGBA8Srgb level. Errors: those of DownscaleImage.
	[[nodiscard]] Result<Ref<const TextureData>> MakeShownPhoto(const Image& image);

	// The image of the PNG file `path`, shown: refused when the file is larger than MaxPhotoFileBytes or its header declares a
	// side above MaxPhotoDimension, else decoded and made shown (MakeShownPhoto). Errors: NotFound, Io, Parse, Validation.
	[[nodiscard]] Result<Ref<const TextureData>> LoadShownPhoto(const std::filesystem::path& path);

	class PhotoAlbum
	{
	public:
		explicit PhotoAlbum(PhotoAlbumSpecification specification);
		// Waits for the album's writes, so the next session over the folder finds every photo this one saved.
		~PhotoAlbum();

		PhotoAlbum(const PhotoAlbum&) = delete;
		PhotoAlbum& operator=(const PhotoAlbum&) = delete;

		[[nodiscard]] bool IsAvailable() const { return !m_Specification.Folder.empty(); }
		[[nodiscard]] const std::filesystem::path& GetFolder() const { return m_Specification.Folder; }
		[[nodiscard]] const std::string& GetUnavailableReason() const { return m_Specification.UnavailableReason; }

		// Photos.Take, `request` checked (CheckPhotoRequest, asserted): Pending, or Failed with the reason (see the file
		// comment). Nothing in an unavailable album.
		void Request(const PhotoRequest& request);
		// Photos.GetStatus: the session's last request of `name`, else Saved for a photo the folder holds, else nullopt;
		// Unavailable with its reason in an unavailable album. A request that reads Saved hands its state to the folder index,
		// which answers the same, and past MaxKeptPhotoStates (ScriptLimits.h) Failed states the oldest request's is forgotten
		// (its name then reads as one never requested), so a session's states stay bounded however many names it takes.
		[[nodiscard]] std::optional<PhotoState> GetState(std::string_view name) const;
		// Photos.Delete: removes the folder's <name>.png and its shown image; whether there was one (false in an unavailable
		// album). A Saved or Failed state of the name is forgotten; a Pending one stays, and its write creates the file again.
		[[nodiscard]] bool Delete(std::string_view name);
		// Photos.List: the folder's photos, in byte order.
		[[nodiscard]] std::vector<std::string> List() const;

		// The start of a frame phase: collects finished writes and loads, then releases idle images and trims to the caps.
		void BeginFrame();
		// The end of a frame phase: hands the oldest waiting request (if any) to `capture` and keeps its result (see the
		// file comment); does nothing without one.
		void ServeNext(const std::function<Result<PhotoCapture>(const PhotoRequest&)>& capture);
		// The images of `names` (UiSystem's presentation images: element to photo) in memory, by element, into `images`
		// (replaced); starts a load of each other photo the folder holds. Each image given counts as shown in this frame phase.
		void ResolveShown(const std::map<UUID, std::string>& names, std::map<UUID, Ref<const TextureData>>& images);

		[[nodiscard]] PhotoAlbumStats GetStats() const;
		// Whether the album holds an image of `name` to show (a capture or a finished load).
		[[nodiscard]] bool IsShown(std::string_view name) const { return m_Shown.contains(name); }
	private:
		struct Requested
		{
			PhotoState State{};
			uint64_t Serial = 0;
		};
		struct Waiting
		{
			PhotoRequest Request{};
			uint64_t Serial = 0;
		};
		struct Writing
		{
			std::string Name{};
			uint64_t Serial = 0;
			JobHandle<bool> Job{};
			std::optional<Status> Done{}; // an inline write's result
		};
		struct Loading
		{
			JobHandle<Ref<const TextureData>> Job{};
			std::optional<Result<Ref<const TextureData>>> Done{}; // an inline load's result
		};
		struct Shown
		{
			Ref<const TextureData> Image{};
			uint64_t LastShownFrame = 0;
		};

		void EnsureIndexed() const;
		void SetState(std::string_view name, uint64_t serial, PhotoState state);
		// Forgets the states the folder index answers alike (Saved) and, past MaxKeptPhotoStates, the oldest Failed ones.
		void PruneStates();
		[[nodiscard]] std::optional<std::string> FindCaseClash(std::string_view name) const;
		void KeepShown(const std::string& name, Ref<const TextureData> image);
		// Releases the least recently shown images not shown in this frame phase while the album holds more than `count`
		// images or MaxShownPhotoBytes; returns whether it holds at most `count`.
		bool TrimShown(size_t count);
	private:
		PhotoAlbumSpecification m_Specification{};
		uint64_t m_Frame = 0;
		uint64_t m_NextSerial = 1;
		double m_LastCaptureMilliseconds = 0.0;
		std::map<std::string, Requested, std::less<>> m_Requests{};
		std::deque<Waiting> m_Waiting{};
		std::vector<Writing> m_Writing{};
		mutable bool m_Indexed = false;
		mutable std::set<std::string, std::less<>> m_Folder{};
		std::map<std::string, Shown, std::less<>> m_Shown{};
		std::map<std::string, Loading, std::less<>> m_Loading{};
		std::set<std::string, std::less<>> m_LoadFailed{};
	};

}
