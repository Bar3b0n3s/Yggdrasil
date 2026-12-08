#include "TestsPCH.h"
#include "Engine/Session/PhotoAlbum.h"

#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PlaySession.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/ScriptTestFixture.h"
#include "Support/TempDirectory.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string_view>

// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3C): a play session's photos through a real capture (a host whose
// CapturePhoto renders the request through a ViewportCapture, as the Runtime's and the editor's do).

namespace Engine {

	namespace {

		// A live session's host that captures through `capture` (WaitIdle, ExtractView, Capture: the hosts' order).
		class CapturingHost final : public IPlaySessionHost
		{
		public:
			explicit CapturingHost(ViewportCapture& capture)
				: m_Capture(&capture)
			{
			}
			ScriptEnvironment GetScriptEnvironment() const override { return { .IsEditor = false, .IsHeadless = false }; }
			Status SetScriptCursorMode(CursorMode) override { return {}; }
			CursorMode GetScriptCursorMode() const override { return CursorMode::Normal; }
			void OnScriptError(const ScriptError&, bool) override {}
			void OnScriptPhase(std::string_view, std::string_view) override {}
			Result<PhotoCapture> CapturePhoto(PlaySession& session, const RenderExtractionRequest& request) override
			{
				ENGINE_TRY_ASSIGN(const RenderSnapshot snapshot, session.ExtractView(request));
				ENGINE_TRY_ASSIGN(Image image, m_Capture->Capture({ .Width = request.Width, .Height = request.Height, .MaxDimension = 0 }, snapshot));
				return PhotoCapture{ .Pixels = std::move(image), .Milliseconds = 1.0 };
			}
		private:
			ViewportCapture* m_Capture = nullptr; // documented back-reference: the test's capture
		};

		// A camera at the origin looking down -Z; a World canvas 2 m in front of it, wider than the view, wholly green; a Screen
		// canvas whose red image covers the view's top-left quarter.
		void PopulatePhotoScene(Scene& scene)
		{
			Entity camera = scene.CreateEntity("Camera");
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			Entity board = scene.CreateEntity("Board");
			board.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.0f, -2.0f);
			});
			board.AddComponent<UiCanvasComponent>(UiCanvasComponent{ .RenderMode = UiCanvasRenderMode::World, .WorldWidth = 64, .WorldHeight = 64, .PixelsPerUnit = 8.0f });
			Entity sign = scene.CreateEntity("Sign", board);
			sign.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(1.0f), .Size = glm::vec2(0.0f) });
			sign.AddComponent<UiImageComponent>(UiImageComponent{ .Color = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f) });
			Entity hud = scene.CreateEntity("Hud");
			hud.AddComponent<UiCanvasComponent>(UiCanvasComponent{});
			Entity badge = scene.CreateEntity("Badge", hud);
			badge.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(0.5f), .Size = glm::vec2(0.0f) });
			badge.AddComponent<UiImageComponent>(UiImageComponent{ .Color = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f) });
		}

		[[nodiscard]] glm::u8vec4 PixelAt(const Image& image, uint32_t x, uint32_t y)
		{
			const size_t offset = (static_cast<size_t>(y) * image.Width + x) * 4;
			return { std::to_integer<uint8_t>(image.Pixels[offset]), std::to_integer<uint8_t>(image.Pixels[offset + 1]), std::to_integer<uint8_t>(image.Pixels[offset + 2]),
				std::to_integer<uint8_t>(image.Pixels[offset + 3]) };
		}

		struct PhotoCaptureSetup
		{
			Test::HeadlessGpuFixture& Gpu;
			Test::SceneRendererIntegrationFixture Renderer;
			Scope<ViewportCapture> Capture{};
			Scope<CapturingHost> Host{};
			Test::ScriptTestFixture Scripts{};
			Scope<PlaySession> Session{};

			PhotoCaptureSetup(Test::HeadlessGpuFixture& gpu, const std::filesystem::path& folder)
				: Gpu(gpu), Renderer(gpu, 64, 36)
			{
				Result<Scope<ViewportCapture>> capture = ViewportCapture::CreateForScenes(gpu.GetDevice(), Renderer.Pipelines(), Renderer.Cache(), Renderer.Assets());
				REQUIRE_MESSAGE(capture.has_value(), capture.error().ToString());
				Capture = std::move(*capture);
				Host = CreateScope<CapturingHost>(*Capture);
				PopulatePhotoScene(Scripts.GetScene());
				PlaySessionSpecification specification;
				specification.Registry = &Scripts.GetTypes();
				specification.Assets = &Scripts.GetAssetManager();
				specification.ScriptSchemas = Scripts.GetSchemaSnapshot();
				specification.Serial = 1;
				specification.ViewWidth = 64;
				specification.ViewHeight = 36;
				specification.Host = Host.get();
				specification.Photos = { .Folder = folder };
				auto created = PlaySession::CreateFromScene(specification, Scripts.GetScene());
				REQUIRE_MESSAGE(created.has_value(), (created ? "" : created.error().ToString()));
				Session = std::move(*created);
			}

			// Takes `name` with `options` (a PhotoOptions table) and returns the PNG the album wrote.
			[[nodiscard]] Image Take(std::string_view name, std::string_view options, const std::filesystem::path& folder)
			{
				const auto evaluated = Session->GetScripts()->Evaluate(std::format(R"(Photos.Take("{}", {}))", name, options), {});
				REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
				Session->Tick();
				Session->Tick();
				Result<Image> written = ReadPng(folder / std::format("{}.png", name));
				REQUIRE_MESSAGE(written.has_value(), (written ? "" : written.error().ToString()));
				return std::move(*written);
			}
		};

	}

	TEST_SUITE(Test::GpuSuite)
	{
		TEST_CASE("Photos: a photo equals a viewport.screenshot of the same view and size")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::TempDirectory directory("PhotoCapture");
			PhotoCaptureSetup setup(gpu, directory / "Photos");
			const Image photo = setup.Take("Same", "{ Width = 48, Ui = true }", directory / "Photos");
			CHECK(photo.Width == 48);
			CHECK(photo.Height == 27);
			// viewport.screenshot of the play view: the session's view between ticks, captured at the same size.
			PhotoRequest request{ .Name = "Same", .Width = 48, .Ui = true };
			const Result<RenderSnapshot> view =
				setup.Session->ExtractView(MakePhotoExtractionRequest(request, setup.Session->GetViewSize(), setup.Session->GetProjectSettings()));
			REQUIRE_MESSAGE(view.has_value(), view.error().ToString());
			const Result<Image> screenshot = setup.Capture->Capture({ .Width = 48, .Height = 27, .MaxDimension = 0 }, *view);
			REQUIRE_MESSAGE(screenshot.has_value(), screenshot.error().ToString());
			const Result<Image> encoded = ConvertToRgba8(*screenshot);
			REQUIRE(encoded.has_value());
			CHECK(photo.Pixels == encoded->Pixels);
		}

		TEST_CASE("Photos: a photo without UI leaves the Screen canvases out and keeps the World canvases")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::TempDirectory directory("PhotoWorldUi");
			PhotoCaptureSetup setup(gpu, directory / "Photos");
			const Image withUi = setup.Take("WithUi", "{ Ui = true }", directory / "Photos");
			const Image plain = setup.Take("Plain", "nil", directory / "Photos");
			REQUIRE(withUi.Width == 64);
			REQUIRE(plain.Width == 64);
			// The Screen canvas's red badge covers the top-left quarter with UI and is left out without; the World canvas's green
			// sign fills the rest of the view in both.
			const glm::u8vec4 badge = PixelAt(withUi, 8, 4);
			CHECK(badge.r > 200);
			CHECK(badge.g < 50);
			const glm::u8vec4 under = PixelAt(plain, 8, 4);
			CHECK(under.r < 50);
			CHECK(under.g > 100);
			for (const Image* image : { &withUi, &plain })
			{
				const glm::u8vec4 sign = PixelAt(*image, 48, 27);
				CHECK(sign.r < 50);
				CHECK(sign.g > 100);
			}
		}
	}

}
