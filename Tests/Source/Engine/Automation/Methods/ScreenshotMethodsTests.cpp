#include "TestsPCH.h"

#include "Engine/Automation/Methods/ScreenshotMethods.h"

#include "EditorCore/Automation/AutomationServer.h"
#include "EditorCore/Automation/ScreenshotMethods.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "Engine/Asset/AssetTypeRegistration.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Automation/Methods/AutomationTypes.h"
#include "Engine/Automation/Methods/RegisterSharedMethods.h"
#include "Engine/Automation/Methods/RuntimeAutomationServer.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Core/EventLog.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Mounts/MemoryMount.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Reflection/EnumInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/ColliderDebugDraw.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/NavigationDebugDraw.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Session/PlaySession.h"
#include "Support/AutomationTestClient.h"
#include "Support/EditorTestFixture.h"
#include "Support/GlmApprox.h"
#include "Support/NavigationTestScene.h"
#include "Support/SceneTestFixture.h"

#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

// viewport.screenshot, the handler the Editor and the Runtime share, in process (Architecture §15.2) through the editor's
// server, with CPU captures injected in place of the editor's GPU ones (ScreenshotCaptures), so the method's params, views,
// cameras, results, files and errors are tested without a device. editor.screenshot and how the editor offers both
// screenshot methods are tested in Tests/Source/EditorCore/Automation/ScreenshotMethodsTests.cpp. The real captures are tested on the GPU
// (ViewportCaptureTests.cpp, ImGuiScreenshotTests.cpp, the golden images "LitScene" and "EditorDefaultLayout") and from Python
// (Tests/Automation/test_screenshot.py, test_game_view.py). The Runtime's kept-files directory is tested through its own
// server (RuntimeAutomationServer).

namespace Engine {

	namespace {

		// An RGBA8 image whose pixels encode their position, so a downscale or a mix-up of rows shows.
		Image MakePatternImage(uint32_t width, uint32_t height)
		{
			Result<Image> image = CreateImage(width, height, nvrhi::Format::RGBA8_UNORM);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			for (uint32_t y = 0; y < height; ++y)
			{
				for (uint32_t x = 0; x < width; ++x)
				{
					const size_t offset = (static_cast<size_t>(y) * width + x) * 4;
					image->Pixels[offset + 0] = static_cast<std::byte>(x & 0xFFU);
					image->Pixels[offset + 1] = static_cast<std::byte>(y & 0xFFU);
					image->Pixels[offset + 2] = static_cast<std::byte>((x + y) & 0xFFU);
					image->Pixels[offset + 3] = std::byte{ 0xFF };
				}
			}
			return std::move(*image);
		}

		// An RGBA8 image of hashed noise, which deflate cannot compress: its PNG is about as large as its pixels.
		Image MakeNoiseImage(uint32_t width, uint32_t height)
		{
			Result<Image> image = CreateImage(width, height, nvrhi::Format::RGBA8_UNORM);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			for (size_t index = 0; index < image->Pixels.size(); ++index)
			{
				uint32_t hash = static_cast<uint32_t>(index) * 0x9E3779B9U;
				hash ^= hash >> 16U;
				hash *= 0x85EBCA6BU;
				hash ^= hash >> 13U;
				image->Pixels[index] = static_cast<std::byte>(hash & 0xFFU);
			}
			return std::move(*image);
		}

		// What the injected captures saw.
		struct CaptureLog
		{
			uint32_t ViewCalls = 0;
			uint32_t LastWidth = 0;
			uint32_t LastHeight = 0;
			std::optional<RenderSnapshot> LastSnapshot{};
			uint32_t EditorUiCalls = 0;
		};

		// Captures that render the pattern (the view at the requested size, the UI at 1600x900, the headless editor's window
		// size) and record their calls in `log`, which outlives the server.
		ScreenshotCaptures MakeCaptures(CaptureLog& log)
		{
			CaptureLog* record = &log;
			ScreenshotCaptures captures;
			captures.View = [record](const RenderSnapshot& snapshot, const ViewportScreenshotRequest& request) -> Result<Image>
			{
				++record->ViewCalls;
				record->LastWidth = request.Width;
				record->LastHeight = request.Height;
				record->LastSnapshot = snapshot;
				return MakePatternImage(request.Width, request.Height);
			};
			captures.EditorUi = [record]() -> Result<Image>
			{
				++record->EditorUiCalls;
				return MakePatternImage(1600, 900);
			};
			return captures;
		}

		AutomationServerSpecification MakeScreenshotServerSpecification(CaptureLog& log)
		{
			AutomationServerSpecification specification = Test::MakeTestServerSpecification();
			specification.RendererName = "vulkan";
			specification.Screenshots = MakeCaptures(log);
			return specification;
		}

		// RFC 4648 base64 (with padding) decoded, for the inline data.
		std::vector<std::byte> DecodeBase64(std::string_view text)
		{
			constexpr std::string_view Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			REQUIRE(text.size() % 4 == 0);
			std::vector<std::byte> bytes;
			uint32_t group = 0;
			int bits = 0;
			for (const char character : text)
			{
				if (character == '=')
					break;
				const size_t value = Alphabet.find(character);
				REQUIRE(value != std::string_view::npos);
				group = (group << 6U) | static_cast<uint32_t>(value);
				bits += 6;
				if (bits >= 8)
				{
					bits -= 8;
					bytes.push_back(static_cast<std::byte>((group >> static_cast<uint32_t>(bits)) & 0xFFU));
				}
			}
			return bytes;
		}

		std::string ReadString(const Json& value)
		{
			return JsonReader(value).ReadString().value_or(std::string());
		}

		uint32_t ReadUnsigned(const Json& value)
		{
			return JsonReader(value).ReadUInt32().value_or(0);
		}

		Json ParseJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE_MESSAGE(json.has_value(), json.error().ToString());
			return std::move(*json);
		}

		// The pointer of the error's first issue. An error without issues gives a text that is no pointer and names the whole
		// error, so the comparison that called this fails showing it (a REQUIRE here would throw out of that CHECK).
		std::string FirstIssuePointer(const Error& error)
		{
			if (error.GetIssues().empty())
				return std::format("(an error without issues: {})", error.ToString());
			return error.GetIssues().front().JsonPointer;
		}

		// A registry as the Runtime's context builds it (RuntimeApp), frozen.
		Scope<TypeRegistry> CreateRuntimeTypeRegistry()
		{
			Scope<TypeRegistry> registry = CreateScope<TypeRegistry>();
			RegisterBuiltinComponents(*registry);
			RegisterProjectSettingsTypes(*registry);
			RegisterAssetTypes(*registry);
			RegisterAutomationSharedTypes(*registry);
			RegisterSharedMethodTypes(*registry);
			registry->Freeze();
			return registry;
		}

		// A project with the scene Assets/Scenes/Main.scene open, and a client whose server has the CPU captures of `log`.
		class ScreenshotSetup
		{
		public:
			ScreenshotSetup(std::string_view label, CaptureLog& log)
				: m_Fixture(label)
			{
				m_Fixture.CreateAndOpenProject();
				m_Fixture.CreateAndOpenScene();
				m_Client = CreateScope<Test::AutomationTestClient>(m_Fixture.GetEditor(), MakeScreenshotServerSpecification(log));
			}

			[[nodiscard]] Test::EditorTestFixture& GetFixture() { return m_Fixture; }
			[[nodiscard]] Result<Json> Call(std::string_view method, const Json& params) { return m_Client->Call(method, params); }
		private:
			Test::EditorTestFixture m_Fixture;
			Scope<Test::AutomationTestClient> m_Client;
		};

	}

	TEST_SUITE("Automation")
	{
		TEST_CASE("ScreenshotMethods: viewport.screenshot renders the scene view through the injected capture and writes the PNG")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshot", log);

			const Result<Json> shot = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "width", 320 }, { "height", 200 }, { "maxDimension", 4096 } });
			REQUIRE_MESSAGE(shot.has_value(), shot.error().ToString());
			CHECK(log.ViewCalls == 1);
			CHECK(log.LastWidth == 320);
			CHECK(log.LastHeight == 200);
			CHECK((*shot)["view"] == Json("Scene"));
			CHECK((*shot)["target"] == Json("Edit"));
			CHECK(ReadString((*shot)["camera"]["id"]).empty());
			CHECK((*shot)["mimeType"] == Json("image/png"));
			CHECK(ReadUnsigned((*shot)["width"]) == 320);
			CHECK(ReadUnsigned((*shot)["height"]) == 200);
			CHECK(ReadString((*shot)["data"]).empty());

			// The scene view renders through the editor's scene-view camera, extracted for the requested size, at alpha 1.
			REQUIRE(log.LastSnapshot.has_value());
			CHECK(log.LastSnapshot->HasCamera);
			CHECK_FALSE(log.LastSnapshot->Camera.Entity.IsValid());
			CHECK(Test::ApproxEqual(log.LastSnapshot->Camera.Position, glm::vec3(setup.GetFixture().GetEditor().GetSceneViewCamera().Position), 1e-6f));
			CHECK(log.LastSnapshot->Camera.ViewportWidth == 320);
			CHECK(log.LastSnapshot->Camera.ViewportHeight == 200);
			CHECK(log.LastSnapshot->Alpha == 1.0f);

			// The PNG lies in the project's output directory and holds exactly the captured pixels.
			const std::string path = ReadString((*shot)["path"]);
			CHECK(path.contains("Library/Automation/Out/"));
			CHECK(path.ends_with(".png"));
			const Result<Image> written = ReadPng(FileSystem::PathFromUtf8(path));
			REQUIRE_MESSAGE(written.has_value(), written.error().ToString());
			CHECK(written->Pixels == MakePatternImage(320, 200).Pixels);

			// The defaults: the golden-image size, downscaled to 1024 at most (it already fits).
			const Result<Json> defaults = setup.Call("viewport.screenshot", Json{ { "view", "Scene" } });
			REQUIRE_MESSAGE(defaults.has_value(), defaults.error().ToString());
			CHECK(log.LastWidth == DefaultViewportScreenshotWidth);
			CHECK(log.LastHeight == DefaultViewportScreenshotHeight);
			CHECK(ReadString((*defaults)["path"]) != path);
		}

		TEST_CASE("ScreenshotMethods: the scene view shows the edit scene's current transforms and meshes")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotScene", log);
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"Cube","components":{"MeshRenderer":{"Mesh":"engine://Meshes/Cube"}}})")).has_value());
			REQUIRE(setup.Call("entity.update", ParseJson(R"({"entity":"/Cube","components":{"Transform":{"Translation":[3,0,0]}}})")).has_value());
			const uint64_t revision = setup.GetFixture().GetEditor().GetScene().GetRevision();

			REQUIRE(setup.Call("viewport.screenshot", Json{ { "view", "scene" } }).has_value());
			REQUIRE(log.LastSnapshot.has_value());
			REQUIRE(log.LastSnapshot->Meshes.size() == 1);
			CHECK(log.LastSnapshot->Meshes[0].Mesh == BuiltinAssetHandles::CubeMesh);
			CHECK(log.LastSnapshot->Meshes[0].World[3].x == doctest::Approx(3.0f));

			// A later write shows in the next screenshot, and rendering leaves the scene's revision alone.
			REQUIRE(setup.Call("entity.update", ParseJson(R"({"entity":"/Cube","components":{"Transform":{"Translation":[-2,0,0]}}})")).has_value());
			const uint64_t moved = setup.GetFixture().GetEditor().GetScene().GetRevision();
			REQUIRE(setup.Call("viewport.screenshot", Json{ { "view", "scene" } }).has_value());
			CHECK(log.LastSnapshot->Meshes[0].World[3].x == doctest::Approx(-2.0f));
			CHECK(moved > revision);
			CHECK(setup.GetFixture().GetEditor().GetScene().GetRevision() == moved);
		}

		TEST_CASE("ScreenshotMethods: the game view renders the primary camera, and a scene without one is InvalidState")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotGame", log);

			// No primary camera: InvalidState naming the validator's code, before anything renders.
			const Result<Json> none = setup.Call("viewport.screenshot", Json{ { "view", "game" } });
			REQUIRE_FALSE(none.has_value());
			CHECK(none.error().GetCode() == ErrorCode::InvalidState);
			CHECK(none.error().GetMessageText().contains("SCENE_NO_PRIMARY_CAMERA"));
			CHECK(log.ViewCalls == 0);

			const Result<Json> created = setup.Call("entity.create",
				ParseJson(R"({"name":"Camera","components":{"Transform":{"Translation":[0,1,4]},"Camera":{"Primary":true}}})"));
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			const Result<Json> shot = setup.Call("viewport.screenshot", Json{ { "view", "game" }, { "width", 160 }, { "height", 90 } });
			REQUIRE_MESSAGE(shot.has_value(), shot.error().ToString());
			CHECK((*shot)["view"] == Json("Game"));
			CHECK((*shot)["target"] == Json("Edit"));
			CHECK((*shot)["camera"]["path"] == Json("/Camera"));
			CHECK((*shot)["camera"]["name"] == Json("Camera"));
			CHECK((*shot)["camera"]["id"] == (*created)["entity"]["id"]);
			REQUIRE(log.LastSnapshot.has_value());
			CHECK(log.LastSnapshot->HasCamera);
			CHECK(log.LastSnapshot->Camera.ViewportWidth == 160);
			CHECK(Test::ApproxEqual(log.LastSnapshot->Camera.Position, glm::vec3(0.0f, 1.0f, 4.0f), 1e-6f));
		}

		TEST_CASE("ScreenshotMethods: camera renders through a camera entity and refuses other references at /camera")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotCamera", log);
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"Side","components":{"Transform":{"Translation":[5,1,0]},"Camera":{}}})")).has_value());
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"Cube"})")).has_value());

			// Any view takes "camera"; the scene view through a camera entity reports that camera.
			const Result<Json> side = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "camera", "/Side" }, { "width", 64 }, { "height", 64 } });
			REQUIRE_MESSAGE(side.has_value(), side.error().ToString());
			CHECK((*side)["camera"]["path"] == Json("/Side"));
			REQUIRE(log.LastSnapshot.has_value());
			CHECK(Test::ApproxEqual(log.LastSnapshot->Camera.Position, glm::vec3(5.0f, 1.0f, 0.0f), 1e-6f));

			const std::vector<std::pair<std::string, ErrorCode>> refused = {
				{ "/Cube", ErrorCode::InvalidArgument },
				{ "/Nobody", ErrorCode::NotFound },
				{ "", ErrorCode::InvalidArgument },
				{ "not a reference", ErrorCode::InvalidArgument },
			};
			const uint32_t calls = log.ViewCalls;
			for (const auto& [camera, code] : refused)
			{
				INFO(camera);
				const Result<Json> shot = setup.Call("viewport.screenshot", Json{ { "view", "game" }, { "camera", camera } });
				REQUIRE_FALSE(shot.has_value());
				CHECK(shot.error().GetCode() == code);
				CHECK(FirstIssuePointer(shot.error()) == "/camera");
			}
			CHECK(log.ViewCalls == calls);
		}

		TEST_CASE("ScreenshotMethods: the play target needs a play session")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotTarget", log);
			const Result<Json> play = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "target", "play" } });
			REQUIRE_FALSE(play.has_value());
			CHECK(play.error().GetCode() == ErrorCode::InvalidState);
			CHECK(FirstIssuePointer(play.error()) == "/target");
			const Result<Json> edit = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "target", "edit" } });
			REQUIRE_MESSAGE(edit.has_value(), edit.error().ToString());
			CHECK((*edit)["target"] == Json("Edit"));
		}

		TEST_CASE("ScreenshotMethods: maxDimension downscales the PNG and inline returns it as base64")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotInline", log);

			const Result<Json> shot =
				setup.Call("viewport.screenshot", Json{ { "view", "SCENE" }, { "width", 640 }, { "height", 360 }, { "maxDimension", 320 }, { "inline", true } });
			REQUIRE_MESSAGE(shot.has_value(), shot.error().ToString());
			CHECK(log.LastWidth == 640);
			CHECK((*shot)["view"] == Json("Scene"));
			CHECK(ReadUnsigned((*shot)["width"]) == 320);
			CHECK(ReadUnsigned((*shot)["height"]) == 180);
			const Result<Buffer> file = FileSystem::ReadFile(FileSystem::PathFromUtf8(ReadString((*shot)["path"])));
			REQUIRE(file.has_value());
			CHECK(DecodeBase64(ReadString((*shot)["data"])) == *file);
			CHECK((*shot)["inlineOmitted"] == Json(false));
		}

		// ADR 0038, friction F05: viewport.screenshot {width: 1280, height: 720} wrote a 1024 x 576 PNG, maxDimension's 1024
		// applying to a size the caller asked for. With width or height given, maxDimension defaults to the larger rendered
		// side, so the PNG has the requested size; without them it stays 1024, and an explicit maxDimension still downscales.
		TEST_CASE("ScreenshotMethods: a requested width or height keeps its size unless maxDimension is passed")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotRequestedSize", log);
			const auto size = [&setup](const Json& params)
			{
				const Result<Json> shot = setup.Call("viewport.screenshot", params);
				REQUIRE_MESSAGE(shot.has_value(), shot.error().ToString());
				return std::pair{ ReadUnsigned((*shot)["width"]), ReadUnsigned((*shot)["height"]) };
			};
			CHECK(size(Json{ { "view", "scene" }, { "width", 1280 }, { "height", 720 } }) == std::pair{ 1280u, 720u });
			CHECK(size(Json{ { "view", "scene" }, { "width", 1536 } }) == std::pair{ 1536u, DefaultViewportScreenshotHeight });
			CHECK(size(Json{ { "view", "scene" }, { "height", 1200 } }) == std::pair{ DefaultViewportScreenshotWidth, 1200u });
			CHECK(size(Json{ { "view", "scene" }, { "width", 1280 }, { "height", 720 }, { "maxDimension", 1024 } }) == std::pair{ 1024u, 576u });
			CHECK(size(Json{ { "view", "scene" } }) == std::pair{ DefaultViewportScreenshotWidth, DefaultViewportScreenshotHeight });
		}

		TEST_CASE("ScreenshotMethods: inline leaves out a PNG over the inline budget, so the result is never offloaded")
		{
			Test::EditorTestFixture fixture("ViewportScreenshotLargeInline");
			fixture.CreateAndOpenProject();
			fixture.CreateAndOpenScene();
			AutomationServerSpecification specification = Test::MakeTestServerSpecification();
			specification.RendererName = "vulkan";
			specification.Screenshots.View = [](const RenderSnapshot& /*snapshot*/, const ViewportScreenshotRequest& request) -> Result<Image>
			{
				return MakeNoiseImage(request.Width, request.Height);
			};
			// The client offloads results over the threshold, as the TCP clients (the MCP bridge) do.
			Test::AutomationTestClient client(fixture.GetEditor(), specification);

			// 256x256 pixels of noise: a PNG of about 256 KB, whose base64 alone would be far over the 48 KB threshold.
			const Result<Json> large =
				client.Call("viewport.screenshot", Json{ { "view", "scene" }, { "width", 256 }, { "height", 256 }, { "inline", true } });
			REQUIRE_MESSAGE(large.has_value(), large.error().ToString());
			INFO(large->dump().substr(0, 1024));
			REQUIRE_FALSE(large->contains("truncated"));
			CHECK((*large)["mimeType"] == Json("image/png"));
			CHECK((*large)["inlineOmitted"] == Json(true));
			CHECK(ReadString((*large)["data"]).empty());
			const Result<Buffer> largeFile = FileSystem::ReadFile(FileSystem::PathFromUtf8(ReadString((*large)["path"])));
			REQUIRE(largeFile.has_value());
			CHECK(largeFile->size() > MaxInlineScreenshotPngBytes);
			const Result<Image> written = DecodePng(*largeFile);
			REQUIRE_MESSAGE(written.has_value(), written.error().ToString());
			CHECK(written->Pixels == MakeNoiseImage(256, 256).Pixels);

			// A PNG within the budget is returned inline.
			const Result<Json> fitting =
				client.Call("viewport.screenshot", Json{ { "view", "scene" }, { "width", 32 }, { "height", 32 }, { "inline", true } });
			REQUIRE_MESSAGE(fitting.has_value(), fitting.error().ToString());
			CHECK((*fitting)["inlineOmitted"] == Json(false));
			const Result<Buffer> fittingFile = FileSystem::ReadFile(FileSystem::PathFromUtf8(ReadString((*fitting)["path"])));
			REQUIRE(fittingFile.has_value());
			CHECK(fittingFile->size() <= MaxInlineScreenshotPngBytes);
			CHECK(DecodeBase64(ReadString((*fitting)["data"])) == *fittingFile);

			// Without inline nothing is left out.
			const Result<Json> plain = client.Call("viewport.screenshot", Json{ { "view", "scene" }, { "width", 256 }, { "height", 256 } });
			REQUIRE_MESSAGE(plain.has_value(), plain.error().ToString());
			CHECK((*plain)["inlineOmitted"] == Json(false));
			CHECK(ReadString((*plain)["data"]).empty());
		}

		TEST_CASE("ScreenshotMethods: capture annotations and project quality reach the snapshot without persisting")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportAnnotationsCapture", log);
			REQUIRE(setup.Call("project.setSettings", ParseJson(R"({"patch":{"Rendering":{"ShadowMapSize":512,"SsaoHalfResolution":true,"MaxShadedLights":2048,"SsrHalfResolution":true}}})")));
			const auto created = setup.Call("entity.create", ParseJson(R"({"name":"Annotated","components":{"MeshRenderer":{"Mesh":"engine://Meshes/Cube"},"BoxCollider":{}}})"));
			REQUIRE(created);
			const UUID id = JsonReader((*created)["entity"]["id"]).ReadUUID().value();
			auto& editor = setup.GetFixture().GetEditor();
			REQUIRE(editor.SetSelection({ id }, SceneTarget::Edit));
			const uint64_t revision = editor.GetScene().GetRevision();
			const size_t history = editor.GetHistory().GetUndoCount();
			REQUIRE(setup.Call("viewport.screenshot", ParseJson(R"({"view":"scene","width":32,"height":24,"annotate":{"labels":"selection","bounds":true,"axes":true,"colliders":true}})")));
			REQUIRE(log.LastSnapshot);
			const auto& snapshot = *log.LastSnapshot;
			CHECK(snapshot.SceneRevision == revision);
			CHECK(snapshot.Quality.ShadowMapSize == 512);
			CHECK(snapshot.Quality.SsaoHalfResolution);
			CHECK(snapshot.Quality.MaxShadedLights == 2048); // M29 (Docs/Decisions/0044-m29-light-limits.md decision 1)
			CHECK(snapshot.Quality.SsrHalfResolution);
			CHECK(snapshot.Flags == RenderViewFlags::Colliders);
			CHECK(snapshot.SelectedEntities == std::vector<UUID>{ id });
			CHECK(snapshot.Annotations.Labels == RenderAnnotationLabels::Selected);
			CHECK(snapshot.Alpha == 1.0f);
			uint32_t labels = 0, boxes = 0, axes = 0;
			CHECK(snapshot.DebugDraw.IsEmpty());
			for (const auto& command : snapshot.AnnotationDraw.GetCommands())
			{
				if (const auto* label = std::get_if<DebugText>(&command.Shape))
				{
					++labels;
					CHECK(label->Text == "Annotated " + id.ToString().substr(0, 6));
				}
				boxes += std::holds_alternative<DebugBox>(command.Shape) ? 1 : 0;
				axes += std::holds_alternative<DebugLine>(command.Shape) ? 1 : 0;
			}
			CHECK(labels == 1);
			CHECK(boxes == 2); // mesh bounds and real collider outline
			CHECK(axes == 3);
			CHECK(editor.GetScene().GetRevision() == revision);
			CHECK(editor.GetHistory().GetUndoCount() == history);
			REQUIRE(setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "width", 32 }, { "height", 24 } }));
			CHECK(log.LastSnapshot->DebugDraw.GetCommands().empty());
			CHECK(log.LastSnapshot->AnnotationDraw.GetCommands().empty());
			CHECK(log.LastSnapshot->Flags == RenderViewFlags::None);
			CHECK(log.LastSnapshot->Annotations.Labels == RenderAnnotationLabels::None);
			CHECK(log.LastSnapshot->Quality.ShadowMapSize == 512);
			CHECK(editor.GetSelection().front() == id);
		}

		TEST_CASE("ScreenshotMethods: M9 data views include exactly the requested annotations and colliders")
		{
			CaptureLog log;
			ScreenshotSetup setup("DataViewAnnotations", log);
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"Subject","components":{"MeshRenderer":{"Mesh":"engine://Meshes/Cube"},"BoxCollider":{}}})")));
			for (const char* view : { "AO", "ShadowCascades", "Overdraw" })
				for (const char* target : { "edit", "play" })
				{
					INFO(view, " ", target);
					if (std::string_view(target) == "play")
						REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }));
					Json params{ { "view", "scene" }, { "debugView", view }, { "target", target }, { "width", 32 }, { "height", 24 } };
					REQUIRE(setup.Call("viewport.screenshot", params));
					REQUIRE(log.LastSnapshot);
					CHECK(log.LastSnapshot->DebugDraw.GetCommands().empty());
					CHECK(log.LastSnapshot->AnnotationDraw.GetCommands().empty());
					params["annotate"] = Json{ { "labels", Json::array({ "/Subject" }) }, { "bounds", true }, { "axes", true }, { "colliders", true } };
					REQUIRE(setup.Call("viewport.screenshot", params));
					CHECK(log.LastSnapshot->DebugDraw.GetCommands().empty());
					const auto commands = log.LastSnapshot->AnnotationDraw.GetCommands();
					CHECK(commands.size() == 6);
					CHECK(std::ranges::count_if(commands, [](const auto& command)
					{
						return std::holds_alternative<DebugText>(command.Shape);
					}) == 1);
					CHECK(std::ranges::count_if(commands, [](const auto& command)
					{
						return std::holds_alternative<DebugBox>(command.Shape);
					}) == 2);
					CHECK(std::ranges::count_if(commands, [](const auto& command)
					{
						return std::holds_alternative<DebugLine>(command.Shape);
					}) == 3);
					CHECK(log.LastSnapshot->Flags == RenderViewFlags::Colliders);
					if (std::string_view(target) == "play")
						REQUIRE(setup.Call("play.stop", Json::object()));
				}
		}

		// M30 (Docs/Decisions/0045-m30-navigation.md decision 12; World Tree's brief 1): "a debug view of the mesh ... in
		// viewport.screenshot captures, so an agent can see what was baked".
		TEST_CASE("ScreenshotMethods: annotate.navMesh draws the scene's baked navigation mesh in the edit and play scenes")
		{
			CaptureLog log;
			ScreenshotSetup setup("NavMeshAnnotation", log);
			auto& editor = setup.GetFixture().GetEditor();
			static_cast<void>(Test::AddNavigationArena(editor.GetScene()));
			REQUIRE(setup.Call("scene.save", Json::object()));
			REQUIRE(setup.Call("navigation.bake", Json::object()));
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"Camera","components":{"Transform":{"Translation":[0,18,22],"EulerAngles":[-40,0,0]},"Camera":{"Primary":true}}})")));
			REQUIRE(setup.Call("scene.save", Json::object()));
			DebugDrawList expected;
			const size_t lines = AppendNavigationDebugDraw(editor.GetScene(), editor.GetAssets(), expected);
			REQUIRE(lines > 0);
			for (const char* target : { "edit", "play" })
			{
				INFO(target);
				if (std::string_view(target) == "play")
					REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }));
				const Json params{ { "view", "game" }, { "target", target }, { "width", 32 }, { "height", 24 }, { "annotate", Json{ { "navMesh", true } } } };
				REQUIRE(setup.Call("viewport.screenshot", params));
				REQUIRE(log.LastSnapshot);
				CHECK(log.LastSnapshot->Flags == RenderViewFlags::Navigation);
				CHECK(log.LastSnapshot->AnnotationDraw.GetCommands().size() == lines);
				CHECK(log.LastSnapshot->DebugDraw.GetCommands().empty());
				// Without the annotation, nothing.
				REQUIRE(setup.Call("viewport.screenshot", Json{ { "view", "game" }, { "target", target }, { "width", 32 }, { "height", 24 } }));
				CHECK(log.LastSnapshot->AnnotationDraw.GetCommands().empty());
				if (std::string_view(target) == "play")
					REQUIRE(setup.Call("play.stop", Json::object()));
			}
			const auto invalid = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "annotate", Json{ { "navMesh", 1 } } } });
			REQUIRE_FALSE(invalid);
			CHECK(invalid.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(FirstIssuePointer(invalid.error()) == "/annotate/navMesh");
		}

		TEST_CASE("ScreenshotMethods: selection labels come only from a selection of the target scene")
		{
			// The play scene keeps the edit scene's UUIDs: an edit-scene selection must not label the play scene's copy, nor a
			// play-scene selection the edit scene (M9-F22), as the scene view's outline already behaves.
			CaptureLog log;
			ScreenshotSetup setup("ViewportSelectionTarget", log);
			const auto created = setup.Call("entity.create", ParseJson(R"({"name":"Picked","components":{"MeshRenderer":{"Mesh":"engine://Meshes/Cube"}}})"));
			REQUIRE(created);
			const UUID id = JsonReader((*created)["entity"]["id"]).ReadUUID().value();
			auto& editor = setup.GetFixture().GetEditor();
			REQUIRE(editor.SetSelection({ id }, SceneTarget::Edit));
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }));
			// play.start retargets an Edit selection into the play scene (M10-F31); select in the edit scene again while playing.
			CHECK(editor.GetSelectionTarget() == SceneTarget::Play);
			REQUIRE(editor.SetSelection({ id }, SceneTarget::Edit));
			const auto labels = [&setup, &log](std::string_view target)
			{
				Json params{ { "view", "scene" }, { "target", target }, { "width", 32 }, { "height", 24 } };
				params["annotate"] = Json{ { "labels", "selection" } };
				REQUIRE(setup.Call("viewport.screenshot", params));
				REQUIRE(log.LastSnapshot);
				return std::make_pair(log.LastSnapshot->SelectedEntities, static_cast<size_t>(std::ranges::count_if(log.LastSnapshot->AnnotationDraw.GetCommands(), [](const auto& command)
				{
					return std::holds_alternative<DebugText>(command.Shape);
				})));
			};
			const auto editOnPlay = labels("play");
			CHECK(editOnPlay.first.empty());
			CHECK(editOnPlay.second == 0);
			const auto editOnEdit = labels("edit");
			CHECK(editOnEdit.first == std::vector<UUID>{ id });
			CHECK(editOnEdit.second == 1);
			REQUIRE(editor.SetSelection({ id }, SceneTarget::Play));
			const auto playOnPlay = labels("play");
			CHECK(playOnPlay.first == std::vector<UUID>{ id });
			CHECK(playOnPlay.second == 1);
			const auto playOnEdit = labels("edit");
			CHECK(playOnEdit.first.empty());
			CHECK(playOnEdit.second == 0);
			REQUIRE(setup.Call("play.stop", Json::object()));
		}

		TEST_CASE("ScreenshotMethods: annotation validation is located and precedes capture")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportAnnotationsInvalid", log);
			const std::vector<std::pair<Json, std::string>> invalid = {
				{ Json(), "/annotate" },
				{ Json::array(), "/annotate" },
				{ Json{ { "labels", true } }, "/annotate/labels" },
				{ Json{ { "labels", "typo" } }, "/annotate/labels" },
				{ Json{ { "labels", Json::array({ 42 }) } }, "/annotate/labels/0" },
				{ Json{ { "labels", Json::array({ "" }) } }, "/annotate/labels/0" },
				{ Json{ { "bounds", 1 } }, "/annotate/bounds" },
				{ Json{ { "axes", "true" } }, "/annotate/axes" },
				{ Json{ { "colliders", Json::object() } }, "/annotate/colliders" },
				{ Json{ { "typo", true } }, "/annotate/typo" },
			};
			for (const auto& [annotation, pointer] : invalid)
			{
				INFO(annotation.dump());
				const auto result = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "annotate", annotation } });
				REQUIRE_FALSE(result);
				CHECK(result.error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(FirstIssuePointer(result.error()) == pointer);
			}
			const auto missing = setup.Call("viewport.screenshot", ParseJson(R"({"view":"scene","annotate":{"labels":["/Missing"]}})"));
			REQUIRE_FALSE(missing);
			CHECK(missing.error().GetCode() == ErrorCode::NotFound);
			CHECK(FirstIssuePointer(missing.error()) == "/annotate/labels/0");
			CHECK(log.ViewCalls == 0);
		}

		TEST_CASE("ScreenshotMethods: explicit annotations resolve against the addressed play scene and use its collider pose")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportAnnotationsPlay", log);
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"Body","components":{"BoxCollider":{},"RigidBody":{"Type":"Kinematic"}}})")));
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true } }));
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"OnlyPlay","target":"play"})")));
			REQUIRE(setup.Call("entity.update", ParseJson(R"({"entity":"/Body","target":"play","components":{"Transform":{"Translation":[2,0,0]}}})")));
			REQUIRE(setup.Call("viewport.screenshot", ParseJson(R"({"view":"scene","target":"play","width":32,"height":24,"annotate":{"labels":["/OnlyPlay","/OnlyPlay"],"colliders":true}})")));
			auto& editor = setup.GetFixture().GetEditor();
			REQUIRE(log.LastSnapshot);
			CHECK(log.LastSnapshot->Annotations.LabelEntities.size() == 1);
			CHECK(log.LastSnapshot->SceneRevision == editor.GetPlay().GetSession()->GetScene().GetRevision());
			CHECK(log.LastSnapshot->Alpha == editor.GetPlay().GetSession()->GetViewAlpha());
			bool foundBody = false;
			for (const auto& command : log.LastSnapshot->AnnotationDraw.GetCommands())
				if (const auto* box = std::get_if<DebugBox>(&command.Shape))
				{
					foundBody = true;
					CHECK(box->Center == glm::vec3(2.0f, 0.0f, 0.0f));
					CHECK(command.Color == GetColliderDebugColor(ColliderDebugCategory::Kinematic));
				}
			CHECK(foundBody);
			const uint32_t captures = log.ViewCalls;
			const auto missing = setup.Call("viewport.screenshot", ParseJson(R"({"view":"scene","target":"edit","annotate":{"labels":["/OnlyPlay"]}})"));
			REQUIRE_FALSE(missing);
			CHECK(missing.error().GetCode() == ErrorCode::NotFound);
			CHECK(FirstIssuePointer(missing.error()) == "/annotate/labels/0");
			CHECK(log.ViewCalls == captures);
		}

		TEST_CASE("ScreenshotMethods: debugView renders the named debug view, ignoring case, and empty is Lit")
		{
			// M8 (§8.5; ADR 0009 decision 33 deferred it here; Docs/Decisions/0013-m8-decisions.md decision 12).
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotDebugView", log);
			const std::vector<std::pair<std::string, RenderDebugView>> views = {
				{ "Lit", RenderDebugView::Lit },
				{ "albedo", RenderDebugView::Albedo },
				{ "NORMALS", RenderDebugView::Normals },
				{ "Roughness", RenderDebugView::Roughness },
				{ "Metallic", RenderDebugView::Metallic },
				{ "Emissive", RenderDebugView::Emissive },
				{ "ao", RenderDebugView::AO },
				{ "SHADOWCASCADES", RenderDebugView::ShadowCascades },
				{ "Overdraw", RenderDebugView::Overdraw },
				{ "", RenderDebugView::Lit },
			};
			for (const auto& [name, view] : views)
			{
				INFO(name);
				const Result<Json> shot = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "debugView", name } });
				REQUIRE_MESSAGE(shot.has_value(), shot.error().ToString());
				REQUIRE(log.LastSnapshot.has_value());
				CHECK(log.LastSnapshot->DebugView == view);
			}
			// Without the member the view is Lit.
			REQUIRE(setup.Call("viewport.screenshot", Json{ { "view", "scene" } }).has_value());
			CHECK(log.LastSnapshot->DebugView == RenderDebugView::Lit);
		}

		// M21 (Docs/Decisions/0032-m21-contract.md decisions 4 and 16, stream A): viewport.screenshot copies the project's
		// SortingLayers.Layers into its extraction request (the one statement ADR 0028's phase-2 ledger grants M21 in
		// ScreenshotMethods.cpp), so a capture draws the sprites in the project's layer order, never every sprite in the first
		// layer.
		TEST_CASE("ScreenshotMethods: viewport.screenshot extracts sprites in the project's sorting layers")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotSortingLayers", log);
			const Result<Json> layers = setup.Call("project.setSettings", ParseJson(R"({"patch":{"SortingLayers":{"Layers":["Default","Background","Foreground"]}}})"));
			REQUIRE_MESSAGE(layers.has_value(), layers.error().ToString());
			// Front comes first in canonical order and has the lower OrderInLayer: only its sorting layer draws it last.
			const Result<Json> front = setup.Call("entity.create", ParseJson(R"({"name":"Front","components":{"SpriteRenderer":{"SortingLayer":"Foreground","OrderInLayer":0}}})"));
			const Result<Json> back = setup.Call("entity.create", ParseJson(R"({"name":"Back","components":{"SpriteRenderer":{"SortingLayer":"Background","OrderInLayer":5}}})"));
			REQUIRE_MESSAGE(front.has_value(), front.error().ToString());
			REQUIRE_MESSAGE(back.has_value(), back.error().ToString());
			const Result<Json> shot = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "width", 32 }, { "height", 24 } });
			REQUIRE_MESSAGE(shot.has_value(), shot.error().ToString());
			REQUIRE(log.LastSnapshot.has_value());
			const auto& sprites = log.LastSnapshot->Sprites;
			REQUIRE(sprites.size() == 2);
			CHECK(sprites[0].Entity == JsonReader((*back)["entity"]["id"]).ReadUUID().value());
			CHECK(sprites[0].SortingLayer == 1);
			CHECK(sprites[1].Entity == JsonReader((*front)["entity"]["id"]).ReadUUID().value());
			CHECK(sprites[1].SortingLayer == 2);
		}

		// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 28, stream P3): viewport.screenshot passes a play scene's 2D
		// physics system to its render annotations (the one argument, isPlayScene ? session->GetPhysics2D() : nullptr, that
		// the ledger amendment on main of 2026-11-02 grants M21 in ScreenshotMethods.cpp), so a play scene's colliders tell a
		// sleeping 2D body from an awake one, as the editor's views do.
		TEST_CASE("ScreenshotMethods: a play scene's screenshot draws a sleeping 2D body's collider in the sleeping category")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotSleeping2D", log);
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"Ground","components":{"Transform":{"Translation":[0,-0.5,0]},
				"RigidBody2D":{"Type":"Static"},"BoxCollider2D":{"HalfExtents":[20,0.5]}}})")));
			REQUIRE(setup.Call("entity.create", ParseJson(R"({"name":"Crate","components":{"Transform":{"Translation":[0,0.5,0]},
				"RigidBody2D":{},"BoxCollider2D":{}}})")));
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "mode", "simulate" } }));
			// Three seconds at the default 60 Hz: the crate rests on the ground and sleeps.
			REQUIRE(setup.Call("play.step", Json{ { "ticks", 180 }, { "render", "none" } }));
			const Result<Json> shot = setup.Call("viewport.screenshot", ParseJson(R"({"view":"scene","target":"play","width":32,"height":24,"annotate":{"colliders":true}})"));
			REQUIRE_MESSAGE(shot.has_value(), shot.error().ToString());
			REQUIRE(log.LastSnapshot.has_value());
			// The ground's four edges in the Static colour, the crate's four in the Sleeping one.
			uint32_t staticLines = 0;
			uint32_t sleepingLines = 0;
			for (const DebugDrawCommand& command : log.LastSnapshot->AnnotationDraw.GetCommands())
			{
				if (!std::holds_alternative<DebugLine>(command.Shape))
					continue;
				staticLines += command.Color == GetColliderDebugColor(ColliderDebugCategory::Static) ? 1U : 0U;
				sleepingLines += command.Color == GetColliderDebugColor(ColliderDebugCategory::Sleeping) ? 1U : 0U;
			}
			CHECK(staticLines == 4);
			CHECK(sleepingLines == 4);
		}

		TEST_CASE("ScreenshotMethods: an unknown debug view is InvalidArgument at /debugView naming the valid views")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotBadDebugView", log);
			const Result<Json> shot = setup.Call("viewport.screenshot", Json{ { "view", "scene" }, { "debugView", "Wireframe" } });
			REQUIRE_FALSE(shot.has_value());
			CHECK(shot.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(FirstIssuePointer(shot.error()) == "/debugView");
			CHECK(shot.error().ToString().contains("Albedo"));
			CHECK(log.ViewCalls == 0);
		}

		// M23 (Docs/Decisions/0034-m23-contract.md decisions 5 and 20): the debugView descriptions of viewport.screenshot and
		// viewport.setOptions name the registered RenderDebugView enum instead of listing the views, and the generated
		// references and the MCP schema list its entries, so it holds every view the parameters parse, under the same names.
		TEST_CASE("ScreenshotMethods: the registered RenderDebugView enum holds every debug view under the name debugView parses")
		{
			const Scope<TypeRegistry> registry = CreateRuntimeTypeRegistry();
			const EnumInfo* views = registry->FindEnum<RenderDebugView>();
			REQUIRE(views != nullptr);
			CHECK(views->GetName() == "RenderDebugView");
			const std::span<const EnumEntry> entries = views->GetEntries();
			REQUIRE(entries.size() == RenderDebugViewCount);
			for (uint32_t index = 0; index < RenderDebugViewCount; ++index)
			{
				const RenderDebugView view = static_cast<RenderDebugView>(index);
				CAPTURE(RenderDebugViewToString(view));
				CHECK(entries[index].Value == static_cast<int64_t>(index));
				CHECK(entries[index].Name == RenderDebugViewToString(view));
				CHECK(ParseRenderDebugView(entries[index].Name) == view);
				CHECK_FALSE(entries[index].Description.empty());
			}
		}

		TEST_CASE("ScreenshotMethods: a missing view and sizes out of range are InvalidArgument")
		{
			CaptureLog log;
			ScreenshotSetup setup("ViewportScreenshotParams", log);

			const std::vector<Json> invalid = {
				Json::object(),
				Json{ { "view", "scene" }, { "width", 0 } },
				Json{ { "view", "scene" }, { "height", MaxViewportScreenshotDimension + 1 } },
				Json{ { "view", "scene" }, { "maxDimension", 0 } },
				Json{ { "view", "top" } },
				Json{ { "view", "scene" }, { "target", "both" } },
			};
			for (const Json& params : invalid)
			{
				INFO(params.dump());
				const Result<Json> shot = setup.Call("viewport.screenshot", params);
				REQUIRE_FALSE(shot.has_value());
				CHECK(shot.error().GetCode() == ErrorCode::InvalidArgument);
			}
			const Result<Json> editor = setup.Call("editor.screenshot", Json{ { "maxDimension", MaxViewportScreenshotDimension + 1 } });
			REQUIRE_FALSE(editor.has_value());
			CHECK(editor.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(log.ViewCalls == 0);
			CHECK(log.EditorUiCalls == 0);
		}

		// Docs/Decisions/0030-m19-contract.md decision 9 (A-SHOTS): the Runtime has no project, so keep writes the PNG below
		// user://Automation/Kept/ (the game's user-data folder), named like its output files, from the server's one file
		// sequence, and the response names it beside the sessions directory, as Out/.
		TEST_CASE("ScreenshotMethods: the Runtime keeps a screenshot below user://Automation/Kept, beside its output directory")
		{
			const Scope<TypeRegistry> registry = CreateRuntimeTypeRegistry();
			Test::SceneTestFixture scene;
			scene.GetScene().CreateEntity("Camera").AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			PlaySessionSpecification sessionSpecification;
			sessionSpecification.Registry = registry.get();
			Result<Scope<PlaySession>> session = PlaySession::CreateFromScene(sessionSpecification, scene.GetScene());
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			EventLog events;
			VirtualFileSystem vfs;
			REQUIRE(vfs.Mount("user", CreateScope<MemoryMount>()).has_value());
			CaptureLog log;
			const std::filesystem::path sessions = std::filesystem::path("Games") / "Tiny" / "Automation" / "Sessions";
			RuntimeAutomationServerSpecification specification{ .GameName = "Tiny", .RendererName = "vulkan", .SessionsDirectory = sessions };
			specification.View = MakeCaptures(log).View;
			Result<Scope<RuntimeAutomationServer>> server = RuntimeAutomationServer::Create(*registry, events, vfs, **session, specification);
			REQUIRE_MESSAGE(server.has_value(), server.error().ToString());
			const ClientId client = (*server)->ConnectInProcess("test");
			int64_t nextId = 0;
			const auto shoot = [&server, client, &nextId](Json params) -> Json
			{
				(*server)->SubmitInProcess(client, RpcRequest{ .Id = Json(++nextId), .Method = "viewport.screenshot", .Params = std::move(params), .TranscriptLine = std::nullopt });
				(*server)->Pump();
				std::vector<Json> responses = (*server)->TakeInProcessResponses(client);
				REQUIRE(responses.size() == 1);
				REQUIRE_MESSAGE(responses.front().contains("result"), responses.front().dump());
				return responses.front()["result"];
			};

			const Json kept = shoot(Json{ { "view", "game" }, { "width", 64 }, { "height", 32 }, { "keep", true } });
			const Json plain = shoot(Json{ { "view", "game" }, { "width", 64 }, { "height", 32 } });
			CHECK(log.ViewCalls == 2);
			const std::filesystem::path keptPath = FileSystem::PathFromUtf8(ReadString(kept["path"]));
			const std::filesystem::path plainPath = FileSystem::PathFromUtf8(ReadString(plain["path"]));
			CHECK(keptPath.parent_path() == sessions.parent_path() / "Kept");
			CHECK(plainPath.parent_path() == sessions.parent_path() / "Out");
			const std::string keptName = FileSystem::PathToUtf8(keptPath.filename());
			CHECK(keptName.ends_with("-00000001.png"));
			CHECK(FileSystem::PathToUtf8(plainPath.filename()).ends_with("-00000002.png"));
			const Result<VfsPath> keptFile = VfsPath::Create("user", "Automation/Kept/" + keptName);
			REQUIRE(keptFile.has_value());
			const Result<Buffer> png = vfs.ReadFile(*keptFile);
			REQUIRE_MESSAGE(png.has_value(), png.error().ToString());
			const Result<Image> image = DecodePng(*png);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			CHECK(image->Pixels == MakePatternImage(64, 32).Pixels);
		}
	}

}
