#include "TestsPCH.h"

#include "Engine/Renderer/DepthOfFieldPass.h"

#include "Engine/Asset/MaterialData.h"
#include "Engine/Graphics/GpuResourceTracker.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/GraphicsSpecification.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraLensComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/DeviceLossTest.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string_view>
#include <vector>

// The DepthOfField pass (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3F; Renderer/DepthOfFieldPass.h) and where a
// camera lens applies (decision 3E): the constants' thin lens, then the GPU cases on two emissive props, a near one on the
// left and a far one on the right, through a 20-degree camera at 128 x 128 (CocScale about 9 pixels focused at 2 m).

namespace Engine {

	namespace {

		constexpr uint32_t Size = 128;
		constexpr float Fov = 20.0f;
		const AssetHandle QuadMesh(8910); // SceneRendererIntegrationFixture's quad
		const AssetHandle WhiteMaterial(0x60D0F);
		// A display-encoded channel between these is part of an edge's gradient, neither the black background nor the white
		// props.
		constexpr int GradientLow = 26;
		constexpr int GradientHigh = 229;

		void PublishWhite(Test::SceneRendererIntegrationFixture& fixture)
		{
			auto white = CreateRef<MaterialData>();
			white->BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			white->Emissive = glm::vec3(1.0f);
			fixture.Assets().Publish(WhiteMaterial, white);
		}

		RenderLens MakeLens(float focus)
		{
			return RenderLens{ .Enabled = true, .DepthOfField = true, .FocusDistance = focus, .FStop = 1.4f, .Quality = RenderLensQuality::High, .MaxBlur = 64.0f };
		}

		// The two props, the near one 2 m away on the left half of the image and the far one 12 m away on the right half,
		// each about 43 pixels square, white on black, seen through `lens`.
		RenderSnapshot MakeProps(const Test::SceneRendererIntegrationFixture& fixture, const RenderLens& lens = {})
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Camera.VerticalFov = Fov;
			snapshot.Camera.FarClip = 100.0f;
			snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, Fov, 2.0f, 0.1f, 100.0f, Size, Size);
			snapshot.Camera.Lens = lens;
			snapshot.PickTable.clear();
			snapshot.Meshes = {
				{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(-0.18f, 0.0f, -2.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.12f)),
					.Mesh = QuadMesh,
					.Materials = { WhiteMaterial },
					.Entity = UUID(901) },
				{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(1.08f, 0.0f, -12.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.72f)),
					.Mesh = QuadMesh,
					.Materials = { WhiteMaterial },
					.Entity = UUID(902) },
			};
			return snapshot;
		}

		// The pixels of `image` in columns [begin, end) whose red channel lies on an edge's gradient: about the props' perimeter
		// times their blur width, near zero for a sharp prop.
		uint32_t CountGradient(const Image& image, uint32_t begin, uint32_t end)
		{
			uint32_t count = 0;
			for (uint32_t y = 0; y < image.Height; ++y)
			{
				for (uint32_t x = begin; x < end; ++x)
				{
					const int value = Test::SceneRendererIntegrationFixture::Channel(image, x, y);
					count += value >= GradientLow && value <= GradientHigh ? 1U : 0U;
				}
			}
			return count;
		}

		// The near prop's half of the image and the far prop's.
		uint32_t CountNear(const Image& image)
		{
			return CountGradient(image, 0, Size / 2);
		}

		uint32_t CountFar(const Image& image)
		{
			return CountGradient(image, Size / 2, Size);
		}

		bool Recorded(SceneRenderer& renderer, std::string_view row)
		{
			return Test::SceneRendererIntegrationFixture::FindPass(renderer.GetRenderStats(), row) != nullptr;
		}

		// Renders `snapshot` into a command list of its own and submits it, returning Render's status.
		Status RenderStatus(GraphicsDevice& device, SceneRenderer& renderer, const RenderSnapshot& snapshot)
		{
			Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
			REQUIRE_MESSAGE(list.has_value(), list.error().ToString());
			(*list)->open();
			const Status rendered = renderer.Render(**list, snapshot);
			(*list)->close();
			renderer.OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(**list));
			return rendered;
		}

		// A scene of the two props as entities, a primary camera and, when `finder` is set, a viewfinder camera with a
		// CameraTarget of `path` shown by a raw image over the whole screen.
		struct LensScene
		{
			Test::SceneTestFixture Fixture{};
			Entity Main{};
			Entity Finder{};
		};

		void BuildLensScene(LensScene& built, bool finder, CameraTargetPath path)
		{
			Scene& scene = built.Fixture.GetScene();
			const auto addProp = [&scene](std::string_view name, glm::vec3 position, float scale)
			{
				Entity prop = scene.CreateEntity(name);
				prop.Patch<TransformComponent>([position, scale](TransformComponent& transform)
				{
					transform.Translation = position;
					transform.Scale = glm::vec3(scale);
				});
				prop.AddComponent<MeshRendererComponent>(MeshRendererComponent{ .Mesh = TypedAssetHandle<AssetType::Mesh>(QuadMesh),
					.Materials = { TypedAssetHandle<AssetType::Material>(WhiteMaterial) } });
			};
			addProp("Near", glm::vec3(-0.18f, 0.0f, -2.0f), 0.12f);
			addProp("Far", glm::vec3(1.08f, 0.0f, -12.0f), 0.72f);
			const CameraComponent camera{ .VerticalFov = Fov, .FarClip = 100.0f, .Clear = ClearMode::Color, .ClearColor = glm::vec3(0.0f) };
			built.Main = scene.CreateEntity("Main");
			CameraComponent primary = camera;
			primary.Primary = true;
			built.Main.AddComponent<CameraComponent>(primary);
			if (finder)
			{
				built.Finder = scene.CreateEntity("Finder");
				built.Finder.AddComponent<CameraComponent>(camera);
				built.Finder.AddComponent<CameraTargetComponent>(CameraTargetComponent{ .Width = Size, .Height = Size, .UpdateInterval = 1, .Path = path });
				Entity canvas = scene.CreateEntity("Hud");
				canvas.AddComponent<UiCanvasComponent>();
				Entity image = scene.CreateEntity("Viewfinder", canvas);
				image.AddComponent<UiRectComponent>(UiRectComponent{ .AnchorMin = glm::vec2(0.0f), .AnchorMax = glm::vec2(1.0f), .Size = glm::vec2(0.0f) });
				image.AddComponent<UiRawImageComponent>(UiRawImageComponent{ .Camera = built.Finder.GetUUID() });
			}
			TransformSystem::Update(scene);
		}

		RenderSnapshot ExtractLensScene(const Scene& scene, RenderCameraSource source, uint64_t frame)
		{
			RenderExtractionRequest request;
			request.Camera = source;
			request.Width = Size;
			request.Height = Size;
			request.ExplicitCamera.Position = glm::vec3(0.0f, 0.0f, 0.5f);
			request.ExplicitCamera.Target = glm::vec3(0.0f, 0.0f, -1.0f);
			Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			snapshot->FrameIndex = frame;
			return std::move(*snapshot);
		}

	}

	TEST_SUITE("Renderer")
	{
		// The thin lens (Shared/DepthOfFieldConstants.h): f = 12 mm / tan(fov / 2), CocScale = f^2 H / (24 N (s - f)), the
		// focus taken at 2 f at least, MaxRadius MaxBlur H / 1080, the quality's taps; every value bounded, a non-finite one
		// taking its default.
		TEST_CASE("DepthOfFieldPass: the constants fold the thin lens and bound every lens value")
		{
			const RenderLens lens = MakeLens(2.0f);
			const DepthOfFieldConstants constants = MakeDepthOfFieldConstants(lens, Fov, 0.1f, 128, 96);
			const double focal = 12.0 / std::tan(Fov * 0.5 * std::numbers::pi / 180.0);
			const double scale = focal * focal * 96.0 / (24.0 * 1.4 * (2000.0 - focal));
			CHECK(constants.ImageSize == UInt2(128, 96));
			CHECK(constants.HalfSize == UInt2(64, 48));
			CHECK(constants.InverseHalfSize == Float2(1.0f / 64.0f, 1.0f / 48.0f));
			CHECK(constants.Near == 0.1f);
			CHECK(constants.FocusDistance == doctest::Approx(2.0));
			CHECK(constants.CocScale == doctest::Approx(scale).epsilon(1e-5));
			CHECK(constants.MaxRadius == doctest::Approx(64.0 * 96.0 / 1080.0));
			CHECK(constants.TapCount == 48);
			CHECK(MakeDepthOfFieldConstants(RenderLens{ .Quality = RenderLensQuality::Low }, Fov, 0.1f, 8, 8).TapCount == 16);
			CHECK(MakeDepthOfFieldConstants(RenderLens{}, Fov, 0.1f, 8, 8).TapCount == 32);
			// An odd size rounds the half images up.
			CHECK(MakeDepthOfFieldConstants(lens, Fov, 0.1f, 7, 5).HalfSize == UInt2(4, 3));
			CHECK(DepthOfFieldPass::GetHalfDesc(7, 5).width == 4);
			CHECK(DepthOfFieldPass::GetHalfDesc(7, 5).height == 3);

			// A focus nearer than twice the focal length is taken there (decision 4, question 13).
			RenderLens close = lens;
			close.FocusDistance = 0.1f;
			CHECK(MakeDepthOfFieldConstants(close, Fov, 0.1f, 128, 96).FocusDistance == doctest::Approx(2.0 * focal / 1000.0));
			// Bounds and non-finite values.
			const float nan = std::numeric_limits<float>::quiet_NaN();
			const RenderLens wild{ .Enabled = true, .DepthOfField = true, .FocusDistance = nan, .FStop = 0.1f, .Quality = static_cast<RenderLensQuality>(7), .MaxBlur = 1000.0f };
			const DepthOfFieldConstants bounded = MakeDepthOfFieldConstants(wild, nan, -1.0f, 128, 96);
			CHECK(bounded.Near == 0.1f);
			CHECK(bounded.FocusDistance == doctest::Approx(10.0));
			CHECK(bounded.MaxRadius == doctest::Approx(64.0 * 96.0 / 1080.0));
			CHECK(bounded.TapCount == 32);
			const double focal60 = 12.0 / std::tan(30.0 * std::numbers::pi / 180.0);
			CHECK(bounded.CocScale == doctest::Approx(focal60 * focal60 * 96.0 / (24.0 * 0.7 * (10000.0 - focal60))).epsilon(1e-5));
			CHECK(std::isfinite(MakeDepthOfFieldConstants(RenderLens{ .FStop = std::numeric_limits<float>::infinity() }, 179.5f, 0.1f, 1, 1).CocScale));
		}

		// Focused at 2 m, the near prop keeps its hard edges and the far one's spread over several pixels; focused at 12 m,
		// the reverse; without a lens both are sharp.
		TEST_CASE("DepthOfField: focused near, the near prop stays sharp and the far one blurs, and focused far the reverse"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishWhite(fixture);
				const Image sharp = fixture.Render(MakeProps(fixture));
				CHECK_FALSE(Recorded(fixture.Renderer(), "DepthOfField"));
				gpu.GetDevice().RunGarbageCollection();
				const uint64_t texturesWithoutLens = gpu.GetDevice().GetResourceTracker().GetLiveCount(GpuResourceType::Texture);
				const uint32_t sharpNear = CountNear(sharp);
				const uint32_t sharpFar = CountFar(sharp);
				CHECK(sharpNear < 20);
				CHECK(sharpFar < 20);

				const Image focusedNear = fixture.Render(MakeProps(fixture, MakeLens(2.0f)));
				CHECK(Recorded(fixture.Renderer(), "DepthOfField"));
				const uint32_t nearOfNear = CountNear(focusedNear);
				const uint32_t farOfNear = CountFar(focusedNear);
				CAPTURE(nearOfNear);
				CAPTURE(farOfNear);
				CHECK(farOfNear > 3 * nearOfNear);
				CHECK(farOfNear > 500);

				const Image focusedFar = fixture.Render(MakeProps(fixture, MakeLens(12.0f)));
				const uint32_t nearOfFar = CountNear(focusedFar);
				const uint32_t farOfFar = CountFar(focusedFar);
				CAPTURE(nearOfFar);
				CAPTURE(farOfFar);
				CHECK(nearOfFar > 3 * farOfFar);
				CHECK(nearOfFar > 500);

				// The W60.2 review's finding 1: renders without depth of field give its four targets back to the pool, which
				// releases them after its keep frames, so the device holds the textures it held before the lens. Each render is
				// a frame: the device's garbage collection retires its command list, as a frame loop's does.
				CHECK(gpu.GetDevice().GetResourceTracker().GetLiveCount(GpuResourceType::Texture) > texturesWithoutLens);
				for (uint32_t render = 0; render < RenderTargetPool::DefaultKeepFrames + 3; ++render)
				{
					CHECK(fixture.Render(MakeProps(fixture)).IsValid());
					gpu.GetDevice().RunGarbageCollection();
				}
				CHECK(gpu.GetDevice().GetResourceTracker().GetLiveCount(GpuResourceType::Texture) == texturesWithoutLens);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// A lens that draws nothing changes no byte: none, a disabled one, one with depth of field off and no vignette, and
		// depth of field on an orthographic camera; no DepthOfField row records.
		TEST_CASE("DepthOfField: a camera without a lens, or with depth of field off and no vignette, renders the same bytes as before"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishWhite(fixture);
				const Image reference = fixture.Render(MakeProps(fixture));
				RenderLens off = MakeLens(2.0f);
				off.DepthOfField = false;
				RenderLens disabled = MakeLens(2.0f);
				disabled.Enabled = false;
				for (const RenderLens& lens : { RenderLens{}, disabled, off })
				{
					CHECK(fixture.Render(MakeProps(fixture, lens)).Pixels == reference.Pixels);
					CHECK_FALSE(Recorded(fixture.Renderer(), "DepthOfField"));
				}
				RenderSnapshot orthographic = MakeProps(fixture);
				orthographic.Camera.ProjectionKind = RenderProjection::Orthographic;
				orthographic.Camera.Projection = ComputeReverseZProjection(RenderProjection::Orthographic, Fov, 2.0f, 0.1f, 100.0f, Size, Size);
				const Image flat = fixture.Render(orthographic);
				orthographic.Camera.Lens = MakeLens(2.0f);
				CHECK(fixture.Render(orthographic).Pixels == flat.Pixels);
				CHECK_FALSE(Recorded(fixture.Renderer(), "DepthOfField"));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// The pass keeps no history: two captures of one snapshot with TAA (eight warm-up renders each) are byte-identical,
		// and differ from the capture without the lens.
		TEST_CASE("DepthOfField: two captures with TAA render the same bytes" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishWhite(fixture);
				Result<Scope<ViewportCapture>> capture = ViewportCapture::CreateForScenes(gpu.GetDevice(), fixture.Pipelines(), fixture.Cache(), fixture.Assets());
				REQUIRE_MESSAGE(capture.has_value(), capture.error().ToString());
				RenderSnapshot snapshot = MakeProps(fixture, MakeLens(2.0f));
				snapshot.Post.AntiAliasing = RenderAntiAliasing::Taa;
				const ViewportScreenshotRequest request{ .Width = Size, .Height = Size };
				const Result<Image> first = (*capture)->Capture(request, snapshot);
				REQUIRE_MESSAGE(first.has_value(), first.error().ToString());
				const Result<Image> second = (*capture)->Capture(request, snapshot);
				REQUIRE_MESSAGE(second.has_value(), second.error().ToString());
				CHECK(first->Pixels == second->Pixels);
				snapshot.Camera.Lens = {};
				const Result<Image> plain = (*capture)->Capture(request, snapshot);
				REQUIRE_MESSAGE(plain.has_value(), plain.error().ToString());
				CHECK(plain->Pixels != first->Pixels);
				CHECK(CountFar(*first) > 3 * CountFar(*plain));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Where a lens applies (decision 3E): never in a debug view or pixel-art mode; never in the Scene view, whose Explicit
		// camera extraction gives no lens; never in a Simple texture view; and a Full texture view draws its own camera's.
		TEST_CASE("DepthOfField: the debug views, pixel-art mode, the Scene view and a Simple texture view draw no lens, and a Full texture view draws its camera's"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishWhite(fixture);
				RenderLens lens = MakeLens(2.0f);
				lens.VignetteIntensity = 1.0f;
				for (const RenderDebugView view : { RenderDebugView::Albedo, RenderDebugView::Normals, RenderDebugView::AO })
				{
					CAPTURE(static_cast<int>(view));
					RenderSnapshot snapshot = MakeProps(fixture);
					snapshot.DebugView = view;
					const Image plain = fixture.Render(snapshot);
					snapshot.Camera.Lens = lens;
					CHECK(fixture.Render(snapshot).Pixels == plain.Pixels);
					CHECK_FALSE(Recorded(fixture.Renderer(), "DepthOfField"));
				}
				RenderSnapshot pixelArt = MakeProps(fixture);
				pixelArt.Output.PixelArt = true;
				const Image pixelArtPlain = fixture.Render(pixelArt);
				pixelArt.Camera.Lens = lens;
				CHECK(fixture.Render(pixelArt).Pixels == pixelArtPlain.Pixels);
				CHECK_FALSE(Recorded(fixture.Renderer(), "DepthOfField"));

				uint64_t frame = 100;
				// The Scene view: the same scene with and without the primary camera's lens renders the same bytes through the
				// Explicit camera, while the game view (Primary) shows the lens.
				const CameraLensComponent sceneLens{ .DepthOfField = true, .FocusDistance = 2.0f, .FStop = 1.4f, .MaxBlur = 64.0f, .VignetteIntensity = 1.0f };
				{
					LensScene built;
					BuildLensScene(built, false, CameraTargetPath::Simple);
					const Scene& scene = built.Fixture.GetScene();
					const Image editorPlain = fixture.Render(ExtractLensScene(scene, RenderCameraSource::Explicit, ++frame));
					const Image gamePlain = fixture.Render(ExtractLensScene(scene, RenderCameraSource::Primary, ++frame));
					built.Main.AddComponent<CameraLensComponent>(sceneLens);
					const Image editorLens = fixture.Render(ExtractLensScene(scene, RenderCameraSource::Explicit, ++frame));
					CHECK(editorLens.Pixels == editorPlain.Pixels);
					const Image gameLens = fixture.Render(ExtractLensScene(scene, RenderCameraSource::Primary, ++frame));
					CHECK(gameLens.Pixels != gamePlain.Pixels);
				}
				// A viewfinder's texture view: a Simple one draws neither the depth of field nor the vignette of its camera's lens,
				// a Full one draws both.
				for (const CameraTargetPath path : { CameraTargetPath::Simple, CameraTargetPath::Full })
				{
					CAPTURE(static_cast<int>(path));
					LensScene built;
					BuildLensScene(built, true, path);
					const Scene& scene = built.Fixture.GetScene();
					const RenderSnapshot plainSnapshot = ExtractLensScene(scene, RenderCameraSource::Primary, ++frame);
					REQUIRE(plainSnapshot.TextureViews.size() == 1);
					const Image viewPlain = fixture.Render(plainSnapshot);
					built.Finder.AddComponent<CameraLensComponent>(sceneLens);
					const RenderSnapshot lensSnapshot = ExtractLensScene(scene, RenderCameraSource::Primary, ++frame);
					REQUIRE(lensSnapshot.TextureViews.size() == 1);
					CHECK(lensSnapshot.TextureViews[0].Camera.Lens.Enabled);
					const Image viewLens = fixture.Render(lensSnapshot);
					if (path == CameraTargetPath::Simple)
						CHECK(viewLens.Pixels == viewPlain.Pixels);
					else
						CHECK(viewLens.Pixels != viewPlain.Pixels);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Out of memory (§8.14 item 7, ADR 0029 decision 44): under oom-rendertarget the first render target created after the
		// fault is armed is the render's first DepthOfFieldHalf image, so that render draws no depth of field (the same bytes as
		// without the lens, no DepthOfField row) and returns the Gpu error; the next draws it. A device loss
		// (Test::RunDeviceLossTest) drops the pass and its targets with the pipeline set and the renderer, and the render after
		// the recovery draws the same depth of field as before the loss.
		TEST_CASE("DepthOfField: a device loss and an out-of-memory target leave one render without depth of field, and the next draws it"
			* doctest::test_suite(Test::GpuSuite))
		{
			{
				Test::HeadlessGpuFixture gpu({ .InjectFault = GpuFault::OomRenderTarget });
				ENGINE_REQUIRE_GPU(gpu);
				GraphicsDevice& device = gpu.GetDevice();
				{
					Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
					PublishWhite(fixture);
					const Image without = fixture.Render(MakeProps(fixture));
					device.RunGarbageCollection(); // the first frame's collection arms the fault

					RenderSnapshot snapshot = MakeProps(fixture, MakeLens(2.0f));
					++snapshot.FrameIndex;
					const Status failed = RenderStatus(device, fixture.Renderer(), snapshot);
					REQUIRE_FALSE(failed.has_value());
					CHECK(failed.error().GetCode() == ErrorCode::Gpu);
					CHECK_FALSE(device.IsLost());
					CHECK_FALSE(Recorded(fixture.Renderer(), "DepthOfField"));
					CHECK(fixture.Read().Pixels == without.Pixels);

					++snapshot.FrameIndex;
					const Status drawn = RenderStatus(device, fixture.Renderer(), snapshot);
					REQUIRE_MESSAGE(drawn.has_value(), drawn.error().ToString());
					CHECK(Recorded(fixture.Renderer(), "DepthOfField"));
					const Image blurred = fixture.Read();
					CHECK(blurred.Pixels != without.Pixels);
					CHECK(CountFar(blurred) > 3 * CountNear(blurred));
				}
				device.RunGarbageCollection();
			}
			{
				Test::HeadlessGpuFixture gpu;
				ENGINE_REQUIRE_GPU(gpu);
				GraphicsDevice& device = gpu.GetDevice();
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishWhite(fixture);
				const std::vector<std::byte> without = fixture.Render(MakeProps(fixture)).Pixels;
				uint64_t frame = 50;
				Test::DeviceLossTest test;
				test.Owners = { "GpuResourceCache", "SceneRendererPipelines", "SceneRenderer" };
				// One use renders into each of the renderer's frames in flight, so its profiler holds the timer queries of every
				// frame slot before the loss as after the recovery.
				test.Use = [&device, &fixture, &frame]() -> Result<std::vector<std::byte>>
				{
					std::vector<std::byte> pixels;
					for (uint32_t slot = 0; slot < device.GetFramesInFlight(); ++slot)
					{
						RenderSnapshot snapshot = MakeProps(fixture, MakeLens(2.0f));
						snapshot.FrameIndex = ++frame;
						ENGINE_TRY_ASSIGN(nvrhi::CommandListHandle list, device.CreateCommandList());
						list->open();
						const Status rendered = fixture.Renderer().Render(*list, snapshot);
						list->close();
						fixture.Renderer().OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(*list));
						ENGINE_TRY(rendered);
						nvrhi::ITexture* image = fixture.Renderer().GetFinalTexture();
						if (image == nullptr)
							return MakeError(ErrorCode::InvalidState, "the renderer has no final texture");
						Readback readback(device);
						ENGINE_TRY_ASSIGN(Image read, readback.ReadTexture(*image));
						pixels = std::move(read.Pixels);
					}
					return pixels;
				};
				// The renderer reaches its steady state first, so the live counts before the loss are the ones the recovery
				// reproduces.
				for (uint32_t warmUp = 0; warmUp <= RenderTargetPool::DefaultKeepFrames; ++warmUp)
				{
					const Result<std::vector<std::byte>> steady = test.Use();
					REQUIRE_MESSAGE(steady.has_value(), steady.error().ToString());
				}
				const Result<Test::DeviceLossReport> report = Test::RunDeviceLossTest(gpu, test);
				REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
				CHECK(report->Before != without);
				CHECK(Recorded(fixture.Renderer(), "DepthOfField"));
			}
		}
	}

}
