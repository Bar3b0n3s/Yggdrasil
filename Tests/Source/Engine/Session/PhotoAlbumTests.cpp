#include "TestsPCH.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/UiButtonComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/UiSystem.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptLimits.h"
#include "Engine/Session/PhotoAlbum.h"
#include "Engine/Session/PlaySession.h"
#include "Support/ExpectLog.h"
#include "Support/ScriptTestFixture.h"
#include "Support/TempDirectory.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3B): a play session's photo album over a host whose capture returns
// a plain image of the requested size, so the album's rules run without a GPU.

namespace Engine {

	namespace {

		// An image of `width` x `height` RGBA8 pixels, each `value` in every channel (alpha 255).
		[[nodiscard]] Image MakePhotoImage(uint32_t width, uint32_t height, uint8_t value)
		{
			Result<Image> image = CreateImage(width, height, nvrhi::Format::RGBA8_UNORM);
			REQUIRE(image.has_value());
			for (size_t index = 0; index < image->Pixels.size(); ++index)
				image->Pixels[index] = static_cast<std::byte>(index % 4 == 3 ? 255 : value);
			return std::move(*image);
		}

		// Writes a PNG of `width` x `height` named `name` into `folder`.
		void WritePhotoFile(const std::filesystem::path& folder, std::string_view name, uint32_t width, uint32_t height)
		{
			REQUIRE(FileSystem::CreateDirectories(folder).has_value());
			REQUIRE(WritePng(folder / std::format("{}.png", name), MakePhotoImage(width, height, 90)).has_value());
		}

		// A live session's host whose capture returns a plain image of the request's size (or Refusal's error), recording
		// each request and what the session had done when it was asked.
		class PhotoHost final : public IPlaySessionHost
		{
		public:
			ScriptEnvironment GetScriptEnvironment() const override { return { .IsEditor = false, .IsHeadless = false }; }
			Status SetScriptCursorMode(CursorMode) override { return {}; }
			CursorMode GetScriptCursorMode() const override { return CursorMode::Normal; }
			void OnScriptError(const ScriptError&, bool) override {}
			void OnScriptPhase(std::string_view, std::string_view) override {}
			Result<PhotoCapture> CapturePhoto(PlaySession& session, const RenderExtractionRequest& request) override
			{
				Requests.push_back(request);
				ExtractionCounts.push_back(session.GetExtractionCount());
				if (Refusal.has_value())
					return MakeError(ErrorCode::Gpu, "{}", *Refusal);
				return PhotoCapture{ .Pixels = MakePhotoImage(request.Width, request.Height, 200), .Milliseconds = 42.0 };
			}
			std::vector<RenderExtractionRequest> Requests{};
			std::vector<uint64_t> ExtractionCounts{};
			std::optional<std::string> Refusal{};
		};

		// Records the phases each frame enters, and the last phase entered before each capture.
		class PhaseLog final : public IPlaySessionObserver
		{
		public:
			void OnPhase(PlaySession&, PlaySessionPhase phase, uint64_t) override { Phases.push_back(phase); }
			std::vector<PlaySessionPhase> Phases{};
		};

		// A scene with a primary camera, a Screen canvas whose raw image Page shows an authored texture, and a session over
		// the fixture with an album in `folder` (none: unavailable for `reason`).
		struct PhotoSession
		{
			Test::ScriptTestFixture Fixture{};
			PhotoHost Host{};
			PhaseLog Observer{};
			Scope<PlaySession> Session{};
			const AssetHandle PageTexture{ 0x6e4a01 };

			PhotoSession()
			{
				Scene& scene = Fixture.GetScene();
				Entity camera = scene.CreateEntity("Camera");
				camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
				Entity canvas = scene.CreateEntity("Canvas");
				canvas.AddComponent<UiCanvasComponent>(UiCanvasComponent{});
				Entity page = scene.CreateEntity("Page", canvas);
				page.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(0.0f), .Pivot = glm::vec2(0.0f), .Size = glm::vec2(64.0f, 48.0f) });
				page.AddComponent<UiRawImageComponent>(UiRawImageComponent{ .Texture = TypedAssetHandle<AssetType::Texture>(PageTexture) });
			}

			void Start(const std::filesystem::path& folder, std::string reason = {}, bool observe = false)
			{
				PlaySessionSpecification specification;
				specification.Registry = &Fixture.GetTypes();
				specification.Assets = &Fixture.GetAssetManager();
				specification.ScriptSchemas = Fixture.GetSchemaSnapshot();
				specification.Serial = 1;
				specification.ViewWidth = 320;
				specification.ViewHeight = 180;
				specification.Host = &Host;
				specification.Observer = observe ? &Observer : nullptr;
				specification.Photos = { .Folder = folder, .UnavailableReason = std::move(reason) };
				auto created = PlaySession::CreateFromScene(specification, Fixture.GetScene());
				REQUIRE_MESSAGE(created.has_value(), (created ? "" : created.error().ToString()));
				Session = std::move(*created);
			}

			[[nodiscard]] Json Evaluate(std::string_view source)
			{
				const auto evaluated = Session->GetScripts()->Evaluate(source, {});
				REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
				return evaluated->Value.Get();
			}

			// Evaluate, for a statement whose value the test does not read.
			void Run(std::string_view source) { static_cast<void>(Evaluate(source)); }

			// One tick and its frame phase.
			void Frame() { Session->Tick(); }

			[[nodiscard]] UUID PageId() const { return Session->GetScene().FindEntityByPath("/Canvas/Page").GetUUID(); }

			// The Page's raw image item of the game view's last extraction.
			[[nodiscard]] const UiDrawItem* PageItem() const
			{
				for (const UiDrawItem& item : Session->GetLastExtraction().Ui.Items)
				{
					if (item.Kind == UiDrawKind::RawImage && item.Entity == PageId())
						return &item;
				}
				return nullptr;
			}
		};

	}

	namespace Test {

		// The Photos module and the UiRawImage presentation methods in every run mode, for "ScriptApi: every registered
		// function, method, property, operator and constructor has a test": the fixture is no play session, so the module
		// raises (Unsupported); the presentation methods set and read the fixture's UI. The session's behaviour is the cases
		// below.
		void RunPhotosBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			Entity canvas = fixture.GetScene().CreateEntity("Canvas");
			canvas.AddComponent<UiCanvasComponent>(UiCanvasComponent{});
			Entity page = fixture.GetScene().CreateEntity("Page", canvas);
			page.AddComponent<UiRectComponent>(UiRectComponent{});
			page.AddComponent<UiRawImageComponent>(UiRawImageComponent{});
			UiSystem ui;
			fixture.Ui = &ui;
			REQUIRE(fixture.Start().has_value());
			const auto result = fixture.Evaluate(R"(
assert(not pcall(Photos.Take, "Goat"))
assert(not pcall(Photos.GetStatus, "Goat"))
assert(not pcall(Photos.Delete, "Goat"))
assert(not pcall(Photos.List))
local page = Scene.FindByName("Page").UiRawImage
assert(page:GetPresentationImage() == nil)
page:SetPresentationImage("Goat")
assert(page:GetPresentationImage() == "Goat")
assert(not pcall(page.SetPresentationImage, page, "two words"))
page:SetPresentationImage(nil)
return page:GetPresentationImage() == nil
)");
			REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error().ToString()));
			CHECK(result->Value.Get() == Json(true));
			const auto coverage = fixture.GetApi().GetCoverage(mode);
			REQUIRE(coverage.has_value());
			for (const auto& counter : coverage->Members)
			{
				if (counter.Owner == "Photos" || (counter.Owner == "UiRawImage" && counter.Member.ends_with("PresentationImage")))
				{
					CAPTURE(counter.Member);
					CHECK(counter.Calls > 0);
				}
			}
			snapshots.push_back(*coverage);
		}

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("Photos: Take refuses a name outside 1 to 64 bytes of letters, digits, underscores and hyphens, a size outside 16 to 8192 and a camera that is not one")
		{
			Test::TempDirectory directory("PhotoArguments");
			PhotoSession play;
			play.Start(directory / "Photos");
			CHECK(play.Evaluate(R"(
local function refused(...) return not pcall(Photos.Take, ...) end
local dead = Scene.CreateEntity("Dead")
dead:AddComponent("Camera")
Scene.Destroy(dead)
return {
	refused(""), refused(string.rep("a", 65)), refused("two words"), refused("goat.png"), refused("R\195\169"), refused(5),
	refused("Goat", { Width = 8 }), refused("Goat", { Height = 9000 }), refused("Goat", { Width = 15 }), refused("Goat", { Width = 8193 }),
	refused("Goat", { Width = 100.5 }), refused("Goat", { Width = "100" }), refused("Goat", { Depth = 3 }), refused("Goat", { Ui = 1 }),
	refused("Goat", 7),
	refused("Goat", { Camera = Scene.FindByName("Page") }), refused("Goat", { Camera = dead }), refused("Goat", { Camera = 1 }),
	refused(string.rep("a", 64)), refused("Goat_2-b", { Width = 16, Height = 8192, Ui = true, Camera = Scene.FindByName("Camera") }),
}
)") == Json::array({ true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, false, false }));
			// The W60.1 review's finding 8: a camera option that is no entity is refused by the option's name.
			CHECK(play.Evaluate(R"(
local _, message = pcall(Photos.Take, "Goat", { Camera = 1 })
return { string.find(tostring(message), "options.Camera expected Entity", 1, true) ~= nil, string.find(tostring(message), "argument #", 1, true) == nil }
)") == Json::array({ true, true }));
			// Every refused call queued nothing.
			CHECK(play.Session->GetPhotos().GetStats().Pending == 2);
			CHECK(play.Evaluate(R"(return { pcall(Photos.GetStatus, "two words") })")[0] == Json(false));
		}

		TEST_CASE("Photos: Take never raises for the host's state, and a request past the four waiting reads Failed")
		{
			Test::TempDirectory directory("PhotoQueue");
			PhotoSession play;
			play.Start(directory / "Photos");
			const Json states = play.Evaluate(R"(
for index = 1, 6 do Photos.Take("Shot" .. index) end
local states = {}
for index = 1, 6 do table.insert(states, (Photos.GetStatus("Shot" .. index))) end
local _, reason = Photos.GetStatus("Shot5")
table.insert(states, reason ~= nil and string.find(reason, "waiting") ~= nil)
return states
)");
			CHECK(states == Json::array({ "Pending", "Pending", "Pending", "Pending", "Failed", "Failed", true }));
			// One a frame: the queue drains, and a later request waits again.
			play.Frame();
			play.Run(R"(Photos.Take("Shot5"))");
			CHECK(play.Evaluate(R"(return Photos.GetStatus("Shot5"))") == Json("Pending"));
			for (int frame = 0; frame < 5; ++frame)
				play.Frame();
			CHECK(play.Host.Requests.size() == 5);
			CHECK(play.Evaluate(R"(return #Photos.List())") == Json(5.0));
			// A folder of MaxPhotosPerFolder photos takes no new one, but replaces one it holds.
			Test::TempDirectory full("PhotoFull");
			REQUIRE(FileSystem::CreateDirectories(full.GetPath()).has_value());
			for (size_t index = 0; index < MaxPhotosPerFolder; ++index)
				REQUIRE(FileSystem::WriteNewFile(full / std::format("F{}.png", index), std::span<const std::byte>()).has_value());
			PhotoSession crowded;
			crowded.Start(full.GetPath());
			CHECK(crowded.Evaluate(R"(Photos.Take("New") Photos.Take("F7") return { Photos.GetStatus("New"), Photos.GetStatus("F7") })")
				== Json::array({ "Failed", "Pending" }));
		}

		TEST_CASE("Photos: GetStatus, Delete and List raise in a gameplay fixed-step callback and answer in OnUpdate and test cases")
		{
			Test::TempDirectory directory("PhotoPhases");
			PhotoSession play;
			const AssetHandle script(0x7a6002);
			REQUIRE(play.Fixture.AddScript(script, "Assets/Scripts/Album.luau", R"(
local Album = {}
local function calls(self)
	local page = self.Entity.UiRawImage
	return string.format("%s:%s:%s:%s:%s:%s", tostring(pcall(Photos.GetStatus, "Goat")), tostring(pcall(Photos.Delete, "Goat")),
		tostring(pcall(Photos.List)), tostring(pcall(Photos.Take, "Goat")), tostring(pcall(page.SetPresentationImage, page, "Goat")),
		tostring(pcall(page.GetPresentationImage, page)))
end
function Album:OnFixedUpdate()
	if self.Fixed then return end
	self.Fixed = true
	Scene.CreateEntity("fixed:" .. calls(self))
end
function Album:OnUpdate()
	if self.Frame then return end
	self.Frame = true
	Scene.CreateEntity("frame:" .. calls(self))
end
return Script.Define("Album", Album)
)"));
			ScriptSlot slot{};
			slot.Script.SetHandle(script);
			play.Fixture.GetScene().FindEntityByPath("/Canvas/Page").AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			play.Start(directory / "Photos");
			play.Frame();
			const auto named = [&play](std::string_view name)
			{
				return play.Session->GetScene().FindEntityByPath(std::format("/{}", name)).IsValid();
			};
			// The fixed step may take a photo, and nothing else; the frame phase may do everything.
			CHECK(named("fixed:false:false:false:true:false:false"));
			CHECK(named("frame:true:true:true:true:true:true"));
			// An evaluation (as a test case) answers in either phase.
			CHECK(play.Evaluate(R"(return { Photos.GetStatus("Goat"), Photos.Delete("Missing"), #Photos.List() })") == Json::array({ "Pending", false, 0.0 }));
		}

		TEST_CASE("PhotoAlbum: the frame phase serves one request through the host's capture, after the game view's extraction")
		{
			Test::TempDirectory directory("PhotoServe");
			PhotoSession play;
			play.Start(directory / "Photos", {}, true);
			play.Run(R"(Photos.Take("First", { Width = 64 }) Photos.Take("Second", { Height = 90, Ui = true }))");
			CHECK(play.Session->GetPhotos().GetStats().Pending == 2);
			play.Observer.Phases.clear();
			play.Frame();
			// One a frame, after the frame phase's extraction, at the size the options give with the view's aspect.
			REQUIRE(play.Host.Requests.size() == 1);
			CHECK(play.Observer.Phases.back() == PlaySessionPhase::RenderExtraction);
			CHECK(play.Host.ExtractionCounts.front() == play.Session->GetExtractionCount());
			CHECK(play.Host.Requests.front().Camera == RenderCameraSource::Primary);
			CHECK(play.Host.Requests.front().Width == 64);
			CHECK(play.Host.Requests.front().Height == 36);
			CHECK_FALSE(play.Host.Requests.front().ScreenUi);
			play.Frame();
			REQUIRE(play.Host.Requests.size() == 2);
			CHECK(play.Host.Requests.back().Width == 160);
			CHECK(play.Host.Requests.back().Height == 90);
			CHECK(play.Host.Requests.back().ScreenUi);
			play.Frame();
			CHECK(play.Host.Requests.size() == 2);
			CHECK(play.Evaluate(R"(return { Photos.GetStatus("First"), Photos.GetStatus("Second") })") == Json::array({ "Saved", "Saved" }));
			CHECK(play.Session->GetPhotos().GetStats().LastCaptureMilliseconds == 42.0);
			// A camera named by the options is the request's Entity source.
			play.Run(R"(Photos.Take("Third", { Camera = Scene.FindByName("Camera") }))");
			play.Frame();
			REQUIRE(play.Host.Requests.size() == 3);
			CHECK(play.Host.Requests.back().Camera == RenderCameraSource::Entity);
			CHECK(play.Host.Requests.back().CameraEntity == play.Session->GetScene().FindEntityByPath("/Camera").GetUUID());
			CHECK(play.Host.Requests.back().Width == 320);
			CHECK(play.Host.Requests.back().Height == 180);
		}

		TEST_CASE("PhotoAlbum: a served photo is written atomically as a PNG below the folder and reads Saved, or Failed with the write's error")
		{
			Test::TempDirectory directory("PhotoWrite");
			{
				PhotoSession play;
				play.Start(directory / "Photos");
				play.Run(R"(Photos.Take("Goat", { Width = 32, Height = 16 }))");
				CHECK(play.Evaluate(R"(return Photos.GetStatus("Goat"))") == Json("Pending"));
				play.Frame();
				play.Frame();
				CHECK(play.Evaluate(R"(return Photos.GetStatus("Goat"))") == Json("Saved"));
				const Result<Image> written = ReadPng(directory / "Photos/Goat.png");
				REQUIRE(written.has_value());
				CHECK(written->Width == 32);
				CHECK(written->Height == 16);
				CHECK(written->Pixels == MakePhotoImage(32, 16, 200).Pixels);
				// Replaced in place, with no backup or temporary left beside it.
				play.Run(R"(Photos.Take("Goat", { Width = 16, Height = 16 }))");
				play.Frame();
				play.Frame();
				REQUIRE(ReadPng(directory / "Photos/Goat.png").has_value());
				CHECK(ReadPng(directory / "Photos/Goat.png")->Width == 16);
				size_t files = 0;
				std::error_code error;
				for (std::filesystem::directory_iterator entry(directory / "Photos", error), end; !error && entry != end; entry.increment(error))
					++files;
				CHECK(files == 1);
			}
			{
				// A folder that cannot be made (a file in its way) fails the write, with its error.
				REQUIRE(FileSystem::WriteFileAtomic(directory / "Blocked", std::span<const std::byte>()).has_value());
				PhotoSession play;
				play.Start(directory / "Blocked");
				play.Run(R"(Photos.Take("Goat"))");
				play.Frame();
				play.Frame();
				const Json failed = play.Evaluate(R"(return { Photos.GetStatus("Goat") })");
				REQUIRE(failed.size() == 2);
				CHECK(failed[0] == Json("Failed"));
				CHECK(failed[1].is_string());
				CHECK(failed[1] != Json(""));
			}
			{
				// A failed capture reads Failed with its error.
				PhotoSession play;
				play.Host.Refusal = "the device was lost";
				play.Start(directory / "Lost");
				play.Run(R"(Photos.Take("Goat"))");
				play.Frame();
				const Json failed = play.Evaluate(R"(return { Photos.GetStatus("Goat") })");
				REQUIRE(failed.size() == 2);
				CHECK(failed[0] == Json("Failed"));
				CHECK(failed[1].dump().find("the device was lost") != std::string::npos);
				CHECK_FALSE(FileSystem::Exists(directory / "Lost"));
			}
		}

		TEST_CASE("PhotoAlbum: a photo saved by one session lists, reads Saved and loads in the next session over the same folder")
		{
			Test::TempDirectory directory("PhotoRestart");
			{
				PhotoSession play;
				play.Start(directory / "Photos");
				play.Run(R"(Photos.Take("Cliff", { Width = 40, Height = 30 }))");
				play.Frame();
				play.Frame();
				CHECK(play.Evaluate(R"(return Photos.GetStatus("Cliff"))") == Json("Saved"));
			}
			// A file that is not a photo's (another extension, a name photos cannot have) is not listed.
			REQUIRE(FileSystem::WriteFileAtomic(directory / "Photos/notes.txt", std::span<const std::byte>()).has_value());
			REQUIRE(FileSystem::WriteFileAtomic(directory / "Photos/two words.png", std::span<const std::byte>()).has_value());
			PhotoSession next;
			next.Start(directory / "Photos");
			CHECK(next.Evaluate(R"(return Photos.List())") == Json::array({ "Cliff" }));
			CHECK(next.Evaluate(R"(return Photos.GetStatus("Cliff"))") == Json("Saved"));
			CHECK(next.Evaluate(R"(return Photos.GetStatus("Goat") == nil)") == Json(true));
			next.Run(R"(Scene.FindByName("Page").UiRawImage:SetPresentationImage("Cliff"))");
			next.Frame(); // starts the load
			next.Frame(); // collects it and draws it
			const UiDrawItem* item = next.PageItem();
			REQUIRE(item != nullptr);
			REQUIRE(item->PresentationImage != nullptr);
			CHECK(item->PresentationImage->Width == 40);
			CHECK(item->PresentationImage->Height == 30);
			CHECK(item->PresentationImage->Format == TextureFormat::RGBA8Srgb);
			CHECK(item->Texture == next.PageTexture);
			CHECK(next.Session->GetPhotos().GetStats().Shown == 1);
			// Delete removes the file and the shown image; the element draws as authored again.
			CHECK(next.Evaluate(R"(return { Photos.Delete("Cliff"), Photos.Delete("Cliff") })") == Json::array({ true, false }));
			CHECK_FALSE(FileSystem::Exists(directory / "Photos/Cliff.png"));
			CHECK(next.Evaluate(R"(return #Photos.List())") == Json(0.0));
			next.Frame();
			REQUIRE(next.PageItem() != nullptr);
			CHECK(next.PageItem()->PresentationImage == nullptr);
		}

		TEST_CASE("PhotoAlbum: a missing, oversized or corrupt photo fails to load, and its element keeps its authored image")
		{
			Test::TempDirectory directory("PhotoLoad");
			WritePhotoFile(directory / "Photos", "Wide", MaxPhotoDimension + 1, 1);
			const std::string corrupt = "\x89PNG\r\n\x1a\nnot a photo";
			REQUIRE(FileSystem::WriteFileAtomic(directory / "Photos/Corrupt.png", std::as_bytes(std::span(corrupt))).has_value());
			for (const std::string_view name : { "Missing", "Wide", "Corrupt" })
			{
				CAPTURE(name);
				PhotoSession play;
				play.Start(directory / "Photos");
				play.Run(std::format(R"(Scene.FindByName("Page").UiRawImage:SetPresentationImage("{}"))", name));
				{
					std::optional<Test::ExpectLog> refused;
					if (name != "Missing")
						refused.emplace(LogLevel::Warn, std::format("Cannot show the photo '{}'", name));
					for (int frame = 0; frame < 3; ++frame)
						play.Frame();
				}
				const UiDrawItem* item = play.PageItem();
				REQUIRE(item != nullptr);
				CHECK(item->PresentationImage == nullptr);
				CHECK(item->Texture == play.PageTexture);
				CHECK(play.Session->GetPhotos().GetStats().Shown == 0);
				// The element keeps naming its photo: ui.tree and the script still read it.
				CHECK(play.Evaluate(R"(return Scene.FindByName("Page").UiRawImage:GetPresentationImage())") == Json(std::string(name)));
			}
			CHECK(LoadShownPhoto(directory / "Photos/Wide.png").error().GetCode() == ErrorCode::Validation);
			CHECK(LoadShownPhoto(directory / "Photos/Corrupt.png").error().GetCode() == ErrorCode::Parse);
			CHECK(LoadShownPhoto(directory / "Photos/Missing.png").error().GetCode() == ErrorCode::NotFound);
		}

		TEST_CASE("PhotoAlbum: shown photos are downscaled to 1024 pixels a side and released past 64 images or 256 MiB")
		{
			Test::TempDirectory directory("PhotoShown");
			// Downscaled: a capture of 2048 x 512 is shown at 1024 x 256.
			const Result<Ref<const TextureData>> shown = MakeShownPhoto(MakePhotoImage(2048, 512, 10));
			REQUIRE(shown.has_value());
			CHECK((*shown)->Width == MaxShownPhotoDimension);
			CHECK((*shown)->Height == 256);
			CHECK((*shown)->Mips.size() == 1);
			CHECK((*shown)->Pixels.size() == size_t{ 1024 } * 256 * 4);
			// The byte cap is the count cap's: 64 images of at most 1024 x 1024 RGBA8 texels hold exactly 256 MiB.
			static_assert(MaxShownPhotos * MaxShownPhotoDimension * MaxShownPhotoDimension * 4 == MaxShownPhotoBytes);
			// 65 saved photos, each shown by one element: the album keeps 64 and the 65th waits, drawn as authored.
			for (size_t index = 0; index <= MaxShownPhotos; ++index)
				WritePhotoFile(directory / "Photos", std::format("P{:02}", index), 16, 16);
			PhotoAlbum album({ .Folder = directory / "Photos" });
			std::map<UUID, std::string> names;
			for (size_t index = 0; index <= MaxShownPhotos; ++index)
				names.emplace(UUID(1000 + index), std::format("P{:02}", index));
			std::map<UUID, Ref<const TextureData>> images;
			for (int frame = 0; frame < 3; ++frame)
			{
				album.BeginFrame();
				album.ResolveShown(names, images);
			}
			CHECK(album.GetStats().Shown == MaxShownPhotos);
			CHECK(images.size() == MaxShownPhotos);
			CHECK(album.GetStats().ShownBytes == MaxShownPhotos * 16 * 16 * 4);
			// One element stops showing its photo: the waiting one takes its place.
			names.erase(UUID(1000));
			for (int frame = 0; frame < 3; ++frame)
			{
				album.BeginFrame();
				album.ResolveShown(names, images);
			}
			CHECK(images.size() == MaxShownPhotos);
			CHECK(images.contains(UUID(1000 + MaxShownPhotos)));
			CHECK_FALSE(album.IsShown("P00"));
			// The W60.1 review's finding 1: every element moves to the previous photo, so P64 goes idle and P00 comes back. Only
			// P64 is released: no photo still on screen is, whichever element the walk reaches first.
			names.clear();
			for (size_t index = 1; index <= MaxShownPhotos; ++index)
				names.emplace(UUID(1000 + index), std::format("P{:02}", index - 1));
			album.BeginFrame();
			album.ResolveShown(names, images);
			CHECK(images.size() == MaxShownPhotos - 1);
			CHECK_FALSE(images.contains(UUID(1001)));
			CHECK_FALSE(album.IsShown("P64"));
			CHECK(album.IsShown("P01"));
			CHECK(album.IsShown("P63"));
			// The inline load of P00 lands at the next frame phase.
			album.BeginFrame();
			album.ResolveShown(names, images);
			CHECK(images.size() == MaxShownPhotos);
			CHECK(album.IsShown("P00"));
			// Nothing shown for 120 frame phases releases every image.
			names.clear();
			for (uint64_t frame = 0; frame <= MaxShownPhotoIdleFrames; ++frame)
			{
				album.BeginFrame();
				album.ResolveShown(names, images);
			}
			CHECK(album.GetStats().Shown == 0);
			CHECK(album.GetStats().ShownBytes == 0);
		}

		// The W60.1 review's follow-up 2: a session's request states stay bounded however many names it takes. A saved photo's
		// state is the folder index's (it reads Saved alike), and past MaxKeptPhotoStates Failed states the oldest is forgotten.
		TEST_CASE("PhotoAlbum: a saved photo's state is the folder's, and the oldest failed states are forgotten past 4096")
		{
			Test::TempDirectory directory("PhotoStates");
			PhotoAlbum album({ .Folder = directory / "Photos" });
			const auto capture = [](const PhotoRequest& /*request*/) -> Result<PhotoCapture>
			{
				return PhotoCapture{ .Pixels = MakePhotoImage(16, 16, 7), .Milliseconds = 1.0 };
			};
			for (int index = 0; index < 8; ++index)
			{
				album.Request({ .Name = std::format("Unique{}", index) });
				CHECK(album.GetStats().KeptStates == 1);
				album.ServeNext(capture);
				album.BeginFrame();
				CHECK(album.GetStats().KeptStates == 0);
			}
			for (int index = 0; index < 8; ++index)
				CHECK(album.GetState(std::format("Unique{}", index)) == PhotoState{ PhotoStatus::Saved, {} });
			CHECK(album.List().size() == 8);

			// Four requests wait; every later one in the frame reads Failed, and only the newest MaxKeptPhotoStates of those stay.
			for (int index = 0; index < 4; ++index)
				album.Request({ .Name = std::format("Waiting{}", index) });
			for (size_t index = 0; index < MaxKeptPhotoStates + 2; ++index)
				album.Request({ .Name = std::format("Refused{}", index) });
			CHECK(album.GetStats().KeptStates == 4 + MaxKeptPhotoStates);
			CHECK_FALSE(album.GetState("Refused0").has_value());
			CHECK_FALSE(album.GetState("Refused1").has_value());
			const std::optional<PhotoState> kept = album.GetState("Refused2");
			REQUIRE(kept.has_value());
			CHECK(kept->Status == PhotoStatus::Failed);
			CHECK(album.GetState(std::format("Refused{}", MaxKeptPhotoStates + 1))->Status == PhotoStatus::Failed);
			CHECK(album.GetState("Waiting3")->Status == PhotoStatus::Pending);
		}

		TEST_CASE("PhotoAlbum: a name that differs from a saved photo's only in letter case reads Failed")
		{
			Test::TempDirectory directory("PhotoCase");
			WritePhotoFile(directory / "Photos", "Goat", 16, 16);
			PhotoSession play;
			play.Start(directory / "Photos");
			play.Run(R"(Photos.Take("goat") Photos.Take("Ram") Photos.Take("RAM"))");
			const Json states = play.Evaluate(R"(
local goat, goatReason = Photos.GetStatus("goat")
local ram = Photos.GetStatus("Ram")
local loud, loudReason = Photos.GetStatus("RAM")
return { goat, goatReason, ram, loud, loudReason }
)");
			REQUIRE(states.size() == 5);
			CHECK(states[0] == Json("Failed"));
			CHECK(states[1].dump().find("'Goat'") != std::string::npos);
			CHECK(states[2] == Json("Pending"));
			CHECK(states[3] == Json("Failed"));
			CHECK(states[4].dump().find("'Ram'") != std::string::npos);
			// The exact name is a replacement, not a clash.
			play.Run(R"(Photos.Take("Goat"))");
			CHECK(play.Evaluate(R"(return Photos.GetStatus("Goat"))") == Json("Pending"));
			play.Frame();
			play.Frame();
			play.Frame();
			CHECK(play.Evaluate(R"(return Photos.List())") == Json::array({ "Goat", "Ram" }));
		}

		TEST_CASE("PlaySession: a session that takes and shows photos hashes as one whose host cannot capture")
		{
			Test::TempDirectory directory("PhotoHash");
			WritePhotoFile(directory / "Taken", "Shown", 16, 16);
			WritePhotoFile(directory / "Refused", "Shown", 16, 16);
			const AssetHandle script(0x7a6001);
			const auto run = [&directory, script](std::string_view folder, bool capture)
			{
				PhotoSession play;
				REQUIRE(play.Fixture.AddScript(script, "Assets/Scripts/Shutter.luau", R"(
local Shutter = {}
function Shutter:OnFixedUpdate()
	self.Shots = (self.Shots or 0) + 1
	if self.Shots == 1 then
		Ui.SetFocus(Scene.FindByName("Button"))
	end
	if self.Shots % 3 == 0 then
		Photos.Take("Shot" .. self.Shots)
		self.Entity.UiRawImage.Color = Color.New(self.Shots / 100, 1, 1, 1)
	end
end
function Shutter:OnUpdate()
	self.Entity.UiRawImage:SetPresentationImage("Shown")
	self.Status = Photos.GetStatus("Shot3")
end
return Script.Define("Shutter", Shutter)
)"));
				Entity page = play.Fixture.GetScene().FindEntityByPath("/Canvas/Page");
				// The W60.1 review's finding 4: a button the script focuses, so the ui block is written in every compared hash.
				Entity button = play.Fixture.GetScene().CreateEntity("Button", play.Fixture.GetScene().FindEntityByPath("/Canvas"));
				button.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(0.0f), .Pivot = glm::vec2(0.0f), .Position = glm::vec2(0.0f, 60.0f), .Size = glm::vec2(40.0f, 20.0f) });
				button.AddComponent<UiButtonComponent>(UiButtonComponent{});
				ScriptSlot slot{};
				slot.Script.SetHandle(script);
				page.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
				if (!capture)
					play.Host.Refusal = "this host renders nothing";
				play.Start(directory / folder);
				std::vector<uint64_t> hashes;
				for (int frame = 0; frame < 12; ++frame)
				{
					play.Frame();
					hashes.push_back(play.Session->ComputeStateHash());
				}
				CHECK(play.Host.Requests.size() == 4);
				CHECK_FALSE(play.Session->GetUi().GetInteraction().IsEmpty());
				if (capture)
				{
					CHECK(FileSystem::Exists(directory / folder / "Shot12.png"));
					REQUIRE(play.PageItem() != nullptr);
					CHECK(play.PageItem()->PresentationImage != nullptr);
				}
				else
					CHECK_FALSE(FileSystem::Exists(directory / folder / "Shot3.png"));
				return hashes;
			};
			CHECK(run("Taken", true) == run("Refused", false));
		}

		TEST_CASE("Photos: a session whose album is unavailable reads Unavailable with its reason for every name")
		{
			PhotoSession play;
			play.Start({}, "a replay takes no photos");
			play.Run(R"(Photos.Take("Goat") Scene.FindByName("Page").UiRawImage:SetPresentationImage("Goat"))");
			play.Frame();
			play.Frame();
			CHECK(play.Host.Requests.empty());
			CHECK(play.Evaluate(R"(return { Photos.GetStatus("Goat") })") == Json::array({ "Unavailable", "a replay takes no photos" }));
			CHECK(play.Evaluate(R"(return { Photos.GetStatus("Never") })") == Json::array({ "Unavailable", "a replay takes no photos" }));
			CHECK(play.Evaluate(R"(return { Photos.Delete("Goat"), #Photos.List() })") == Json::array({ false, 0.0 }));
			REQUIRE(play.PageItem() != nullptr);
			CHECK(play.PageItem()->PresentationImage == nullptr);
			CHECK(play.Session->GetPhotos().GetStats().Pending == 0);
		}
	}

}
