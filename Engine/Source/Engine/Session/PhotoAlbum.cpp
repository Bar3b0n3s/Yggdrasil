#include "EnginePCH.h"
#include "Engine/Session/PhotoAlbum.h"

#include "Engine/Asset/TextureData.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Log.h"
#include "Engine/Scripting/ScriptLimits.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <system_error>
#include <utility>

namespace Engine {

	namespace Utils {

		// Whether `a` and `b` are equal but for the letter case of ASCII letters (photo names hold no other letters).
		[[nodiscard]] static bool EqualsIgnoringCase(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
			{
				const auto lower = [](char c)
				{
					return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
				};
				return lower(x) == lower(y);
			});
		}

		[[nodiscard]] static uint32_t ClampPhotoSide(double side)
		{
			const double rounded = std::floor(side + 0.5);
			return static_cast<uint32_t>(std::clamp(rounded, static_cast<double>(MinPhotoDimension), static_cast<double>(MaxPhotoDimension)));
		}

	}

	glm::uvec2 ComputePhotoSize(uint32_t width, uint32_t height, glm::uvec2 viewSize)
	{
		const glm::uvec2 view = glm::max(viewSize, glm::uvec2(1));
		const double aspect = static_cast<double>(view.x) / static_cast<double>(view.y);
		if (width == 0 && height == 0)
			return { Utils::ClampPhotoSide(view.x), Utils::ClampPhotoSide(view.y) };
		if (height == 0)
			return { Utils::ClampPhotoSide(width), Utils::ClampPhotoSide(width / aspect) };
		if (width == 0)
			return { Utils::ClampPhotoSide(height * aspect), Utils::ClampPhotoSide(height) };
		return { Utils::ClampPhotoSide(width), Utils::ClampPhotoSide(height) };
	}

	RenderExtractionRequest MakePhotoExtractionRequest(const PhotoRequest& request, glm::uvec2 viewSize, const ProjectSettings& project)
	{
		const glm::uvec2 size = ComputePhotoSize(request.Width, request.Height, viewSize);
		RenderExtractionRequest extraction;
		extraction.Camera = request.Camera.IsValid() ? RenderCameraSource::Entity : RenderCameraSource::Primary;
		extraction.CameraEntity = request.Camera;
		extraction.Width = size.x;
		extraction.Height = size.y;
		extraction.Quality = { .ShadowMapSize = project.Rendering.ShadowMapSize,
			.SsaoHalfResolution = project.Rendering.SsaoHalfResolution,
			.MaxShadedLights = project.Rendering.MaxShadedLights,
			.SsrHalfResolution = project.Rendering.SsrHalfResolution };
		extraction.SortingLayers = project.SortingLayers.Layers;
		extraction.RenderLayers = project.RenderLayers.Layers;
		extraction.ScreenUi = request.Ui;
		return extraction;
	}

	Result<Ref<const TextureData>> MakeShownPhoto(const Image& image)
	{
		ENGINE_TRY_ASSIGN(Image shown, DownscaleImage(image, MaxShownPhotoDimension));
		auto texture = CreateRef<TextureData>();
		texture->Format = TextureFormat::RGBA8Srgb;
		texture->Width = shown.Width;
		texture->Height = shown.Height;
		texture->Mips.push_back(TextureMip{ .Width = shown.Width, .Height = shown.Height, .Offset = 0, .Size = shown.Pixels.size() });
		texture->Pixels = std::move(shown.Pixels);
		return Ref<const TextureData>(std::move(texture));
	}

	Result<Ref<const TextureData>> LoadShownPhoto(const std::filesystem::path& path)
	{
		ENGINE_TRY_ASSIGN(const FileInfo info, FileSystem::GetInfo(path));
		if (info.IsDirectory)
			return MakeError(ErrorCode::Io, "'{}' is a directory, not a photo", FileSystem::PathToUtf8(path));
		if (info.Size > MaxPhotoFileBytes)
			return MakeError(ErrorCode::Validation, "the photo '{}' is {} bytes, more than the {} a photo may have", FileSystem::PathToUtf8(path), info.Size, MaxPhotoFileBytes);
		ENGINE_TRY_ASSIGN(const Buffer bytes, FileSystem::ReadFile(path));
		ENGINE_TRY_ASSIGN(const glm::uvec2 size, GetPngSize(bytes));
		if (size.x > MaxPhotoDimension || size.y > MaxPhotoDimension)
		{
			return MakeError(ErrorCode::Validation, "the photo '{}' is {}x{} pixels, more than the {} a side a photo may have", FileSystem::PathToUtf8(path), size.x,
				size.y, MaxPhotoDimension);
		}
		ENGINE_TRY_ASSIGN(const Image image, DecodePng(bytes));
		return MakeShownPhoto(image);
	}

	PhotoAlbum::PhotoAlbum(PhotoAlbumSpecification specification)
		: m_Specification(std::move(specification))
	{
	}

	PhotoAlbum::~PhotoAlbum()
	{
		for (Writing& writing : m_Writing)
		{
			if (writing.Job.IsValid())
				static_cast<void>(writing.Job.Wait());
		}
	}

	void PhotoAlbum::EnsureIndexed() const
	{
		if (m_Indexed || !IsAvailable())
			return;
		m_Indexed = true;
		// No folder yet holds no photos; an error while listing keeps those listed so far.
		std::error_code error;
		for (std::filesystem::directory_iterator entries(m_Specification.Folder, error), end; !error && entries != end; entries.increment(error))
		{
			const std::filesystem::directory_entry& entry = *entries;
			std::error_code kind;
			if (!entry.is_regular_file(kind) || kind || entry.path().extension() != ".png")
				continue;
			const std::string name = FileSystem::PathToUtf8(entry.path().stem());
			if (IsValidPhotoName(name))
				m_Folder.insert(name);
		}
	}

	void PhotoAlbum::SetState(std::string_view name, uint64_t serial, PhotoState state)
	{
		const auto found = m_Requests.find(name);
		if (found != m_Requests.end() && found->second.Serial == serial)
			found->second.State = std::move(state);
	}

	void PhotoAlbum::PruneStates()
	{
		std::erase_if(m_Requests, [this](const auto& entry)
		{
			return entry.second.State.Status == PhotoStatus::Saved && m_Folder.contains(entry.first);
		});
		size_t failed = static_cast<size_t>(std::ranges::count_if(m_Requests, [](const auto& entry)
		{
			return entry.second.State.Status == PhotoStatus::Failed;
		}));
		while (failed > MaxKeptPhotoStates)
		{
			auto oldest = m_Requests.end();
			for (auto entry = m_Requests.begin(); entry != m_Requests.end(); ++entry)
			{
				if (entry->second.State.Status == PhotoStatus::Failed && (oldest == m_Requests.end() || entry->second.Serial < oldest->second.Serial))
					oldest = entry;
			}
			m_Requests.erase(oldest);
			--failed;
		}
	}

	std::optional<std::string> PhotoAlbum::FindCaseClash(std::string_view name) const
	{
		const auto clashes = [name](std::string_view other)
		{
			return other != name && Utils::EqualsIgnoringCase(other, name);
		};
		for (const std::string& saved : m_Folder)
		{
			if (clashes(saved))
				return saved;
		}
		for (const Waiting& waiting : m_Waiting)
		{
			if (clashes(waiting.Request.Name))
				return waiting.Request.Name;
		}
		for (const Writing& writing : m_Writing)
		{
			if (clashes(writing.Name))
				return writing.Name;
		}
		return std::nullopt;
	}

	void PhotoAlbum::Request(const PhotoRequest& request)
	{
		ENGINE_CORE_ASSERT(CheckPhotoRequest(request).has_value(), "PhotoAlbum::Request takes a checked request");
		if (!IsAvailable())
			return;
		EnsureIndexed();
		const uint64_t serial = m_NextSerial++;
		Requested& requested = m_Requests[request.Name];
		requested.Serial = serial;
		if (m_Waiting.size() >= MaxPendingPhotos)
		{
			requested.State = { PhotoStatus::Failed, std::format("{} photos are already waiting to be taken (one is taken each frame)", MaxPendingPhotos) };
			PruneStates();
			return;
		}
		if (const std::optional<std::string> clash = FindCaseClash(request.Name))
		{
			requested.State = { PhotoStatus::Failed,
				std::format("the name differs from the photo '{}' only in letter case, which some file systems cannot tell apart", *clash) };
			PruneStates();
			return;
		}
		if (!m_Folder.contains(request.Name))
		{
			// The photos the folder will hold once every waiting and writing photo is written.
			std::set<std::string_view> coming;
			for (const Waiting& waiting : m_Waiting)
				coming.insert(waiting.Request.Name);
			for (const Writing& writing : m_Writing)
				coming.insert(writing.Name);
			size_t total = m_Folder.size();
			for (const std::string_view name : coming)
				total += m_Folder.contains(name) ? 0 : 1;
			if (!coming.contains(request.Name) && total >= MaxPhotosPerFolder)
			{
				requested.State = { PhotoStatus::Failed, std::format("the photo folder already holds {} photos", MaxPhotosPerFolder) };
				PruneStates();
				return;
			}
		}
		requested.State = { PhotoStatus::Pending, {} };
		m_Waiting.push_back(Waiting{ .Request = request, .Serial = serial });
	}

	std::optional<PhotoState> PhotoAlbum::GetState(std::string_view name) const
	{
		if (!IsAvailable())
			return PhotoState{ PhotoStatus::Unavailable, m_Specification.UnavailableReason };
		if (const auto found = m_Requests.find(name); found != m_Requests.end())
			return found->second.State;
		EnsureIndexed();
		if (m_Folder.contains(name))
			return PhotoState{ PhotoStatus::Saved, {} };
		return std::nullopt;
	}

	bool PhotoAlbum::Delete(std::string_view name)
	{
		if (!IsAvailable())
			return false;
		EnsureIndexed();
		m_Shown.erase(std::string(name));
		m_Loading.erase(std::string(name));
		m_LoadFailed.erase(std::string(name));
		if (const auto found = m_Requests.find(name); found != m_Requests.end() && found->second.State.Status != PhotoStatus::Pending)
			m_Requests.erase(found);
		const auto saved = m_Folder.find(name);
		if (saved == m_Folder.end())
			return false;
		m_Folder.erase(saved);
		const Status removed = FileSystem::Remove(m_Specification.Folder / (std::string(name) + ".png"));
		if (!removed && removed.error().GetCode() != ErrorCode::NotFound)
		{
			ENGINE_CORE_WARN("Cannot delete the photo '{}': {}", name, removed.error());
			return false;
		}
		return removed.has_value();
	}

	std::vector<std::string> PhotoAlbum::List() const
	{
		if (!IsAvailable())
			return {};
		EnsureIndexed();
		return { m_Folder.begin(), m_Folder.end() };
	}

	void PhotoAlbum::BeginFrame()
	{
		++m_Frame;
		// Writes finish in any order; each updates its own request (a newer request of the name keeps its own state).
		for (auto writing = m_Writing.begin(); writing != m_Writing.end();)
		{
			if (!writing->Done.has_value())
			{
				if (!writing->Job.IsReady())
				{
					++writing;
					continue;
				}
				const Result<bool>& written = writing->Job.Wait();
				writing->Done = written.has_value() ? Status{} : Status(std::unexpected(written.error()));
			}
			if (writing->Done->has_value())
			{
				m_Folder.insert(writing->Name);
				SetState(writing->Name, writing->Serial, { PhotoStatus::Saved, {} });
			}
			else
				SetState(writing->Name, writing->Serial, { PhotoStatus::Failed, writing->Done->error().GetMessageText() });
			writing = m_Writing.erase(writing);
		}
		PruneStates();
		for (auto loading = m_Loading.begin(); loading != m_Loading.end();)
		{
			if (!loading->second.Done.has_value())
			{
				if (!loading->second.Job.IsReady())
				{
					++loading;
					continue;
				}
				loading->second.Done = loading->second.Job.Take();
			}
			if (loading->second.Done->has_value())
				m_Shown.insert_or_assign(loading->first, Shown{ .Image = std::move(**loading->second.Done), .LastShownFrame = m_Frame });
			else
			{
				ENGINE_CORE_WARN("Cannot show the photo '{}' (its element keeps its own image): {}", loading->first, loading->second.Done->error());
				m_LoadFailed.insert(loading->first);
			}
			loading = m_Loading.erase(loading);
		}
		std::erase_if(m_Shown, [this](const auto& entry)
		{
			return m_Frame - entry.second.LastShownFrame > MaxShownPhotoIdleFrames;
		});
		static_cast<void>(TrimShown(MaxShownPhotos));
	}

	bool PhotoAlbum::TrimShown(size_t count)
	{
		uint64_t bytes = 0;
		for (const auto& [name, shown] : m_Shown)
			bytes += shown.Image->Pixels.size();
		while (m_Shown.size() > count || bytes > MaxShownPhotoBytes)
		{
			auto oldest = m_Shown.end();
			for (auto entry = m_Shown.begin(); entry != m_Shown.end(); ++entry)
			{
				if (entry->second.LastShownFrame < m_Frame && (oldest == m_Shown.end() || entry->second.LastShownFrame < oldest->second.LastShownFrame))
					oldest = entry;
			}
			if (oldest == m_Shown.end())
				return false;
			bytes -= oldest->second.Image->Pixels.size();
			m_Shown.erase(oldest);
		}
		return true;
	}

	void PhotoAlbum::KeepShown(const std::string& name, Ref<const TextureData> image)
	{
		m_Loading.erase(name);
		m_LoadFailed.erase(name);
		m_Shown.insert_or_assign(name, Shown{ .Image = std::move(image), .LastShownFrame = m_Frame });
		static_cast<void>(TrimShown(MaxShownPhotos));
	}

	void PhotoAlbum::ServeNext(const std::function<Result<PhotoCapture>(const PhotoRequest&)>& capture)
	{
		if (m_Waiting.empty())
			return;
		Waiting served = std::move(m_Waiting.front());
		m_Waiting.pop_front();
		Result<PhotoCapture> captured = capture(served.Request);
		if (!captured)
		{
			SetState(served.Request.Name, served.Serial, { PhotoStatus::Failed, std::format("the capture failed: {}", captured.error().GetMessageText()) });
			PruneStates();
			return;
		}
		m_LastCaptureMilliseconds = captured->Milliseconds;
		if (Result<Ref<const TextureData>> shown = MakeShownPhoto(captured->Pixels); shown)
			KeepShown(served.Request.Name, std::move(*shown));
		const std::filesystem::path folder = m_Specification.Folder;
		const std::filesystem::path file = folder / (served.Request.Name + ".png");
		auto write = [folder, file, image = std::move(captured->Pixels)]() -> Result<bool>
		{
			ENGINE_TRY_ASSIGN(const Buffer bytes, EncodePng(image));
			ENGINE_TRY(FileSystem::CreateDirectories(folder));
			ENGINE_TRY(FileSystem::WriteFileAtomic(file, bytes, AtomicWriteOptions{ .KeepBackup = false }));
			return true;
		};
		Writing writing{ .Name = served.Request.Name, .Serial = served.Serial };
		if (m_Specification.Jobs != nullptr)
			writing.Job = m_Specification.Jobs->Submit(std::move(write));
		else
		{
			const Result<bool> written = write();
			writing.Done = written.has_value() ? Status{} : Status(std::unexpected(written.error()));
		}
		m_Writing.push_back(std::move(writing));
	}

	void PhotoAlbum::ResolveShown(const std::map<UUID, std::string>& names, std::map<UUID, Ref<const TextureData>>& images)
	{
		images.clear();
		if (!IsAvailable())
			return;
		// The W60.1 review's finding 1: every image an element shows is marked shown in this frame phase first, so the loads
		// below never trim an image a later element of the walk still shows.
		for (const auto& [element, name] : names)
		{
			if (const auto shown = m_Shown.find(name); shown != m_Shown.end())
			{
				shown->second.LastShownFrame = m_Frame;
				images.emplace(element, shown->second.Image);
			}
		}
		for (const auto& [element, name] : names)
		{
			if (images.contains(element) || m_Loading.contains(name) || m_LoadFailed.contains(name))
				continue;
			EnsureIndexed();
			// A photo the folder does not hold, and one waiting to be taken, has nothing to load yet: its capture shows it.
			const auto requested = m_Requests.find(name);
			if (!m_Folder.contains(name) || (requested != m_Requests.end() && requested->second.State.Status == PhotoStatus::Pending))
				continue;
			// A load waits while every kept image was shown in this frame phase (the cap holds the loads in flight too).
			if (m_Loading.size() >= MaxShownPhotos || !TrimShown(MaxShownPhotos - 1 - m_Loading.size()))
				continue;
			const std::filesystem::path file = m_Specification.Folder / (name + ".png");
			Loading loading;
			if (m_Specification.Jobs != nullptr)
				loading.Job = m_Specification.Jobs->Submit([file]()
				{
					return LoadShownPhoto(file);
				});
			else
				loading.Done = LoadShownPhoto(file);
			m_Loading.emplace(name, std::move(loading));
		}
	}

	PhotoAlbumStats PhotoAlbum::GetStats() const
	{
		PhotoAlbumStats stats;
		stats.Pending = m_Waiting.size() + m_Writing.size();
		stats.Shown = m_Shown.size();
		for (const auto& [name, shown] : m_Shown)
			stats.ShownBytes += shown.Image->Pixels.size();
		stats.LastCaptureMilliseconds = m_LastCaptureMilliseconds;
		stats.KeptStates = m_Requests.size();
		return stats;
	}

}
