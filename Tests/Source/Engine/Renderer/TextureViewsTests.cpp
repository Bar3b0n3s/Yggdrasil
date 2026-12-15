#include "TestsPCH.h"
#include "Engine/Renderer/TextureViews.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/TemporalHistory.h"
#include "Engine/Renderer/UiDrawList.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scripting/ScriptPerformanceStats.h"
#include "Engine/Session/SessionStatistics.h"
#include "Support/DeviceLossTest.h"
#include "Support/ExpectLog.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/TextureCreationFails.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The texture views (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3F to 3L; Renderer/TextureViews.h,
// SceneRendererTextureViews.cpp) and the layer filter (decision 3I), through hand-built snapshots: a 64 x 64 view of a lit
// island (a floor, a dynamic quad, a static set's quad, a calm Rectangle water and a Sky with its shadowed sun), whose target
// cameras' images reach the view through raw images (UiDrawKind::RawImage) at 1:1, with the Point filter, read back from the
// view's image or from captures (ViewportCapture). The rate's case is CPU arithmetic.

namespace Engine {

	namespace {

		constexpr uint32_t Size = 64;
		constexpr AssetHandle FloorMaterial{ 0x5952000000000001ull };
		constexpr AssetHandle RedMaterial{ 0x5952000000000002ull };
		constexpr AssetHandle BrightMaterial{ 0x5952000000000003ull };
		constexpr uint64_t SunEntity = 77;
		constexpr uint64_t TargetEntity = 50;
		constexpr glm::vec4 Magenta(1.0f, 0.0f, 1.0f, 1.0f);

		void PublishAssets(Test::SceneRendererIntegrationFixture& fixture)
		{
			MaterialData floor;
			floor.BaseColor = glm::vec4(0.6f, 0.55f, 0.5f, 1.0f);
			floor.Roughness = 0.9f;
			floor.DoubleSided = true;
			fixture.Assets().Publish(FloorMaterial, CreateRef<MaterialData>(std::move(floor)));
			MaterialData red;
			red.BaseColor = glm::vec4(0.8f, 0.1f, 0.1f, 1.0f);
			red.Roughness = 0.5f;
			red.DoubleSided = true;
			fixture.Assets().Publish(RedMaterial, CreateRef<MaterialData>(std::move(red)));
			MaterialData bright;
			bright.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			bright.Emissive = glm::vec3(1.0f);
			bright.EmissiveStrength = 40.0f;
			bright.DoubleSided = true;
			fixture.Assets().Publish(BrightMaterial, CreateRef<MaterialData>(std::move(bright)));
		}

		// A camera at `eye` looking at `target` for a `width` x `height` view, clearing to the sky, on entity `entity`.
		CameraData MakeCamera(const glm::vec3& eye, const glm::vec3& target, uint32_t width, uint32_t height, uint64_t entity)
		{
			CameraData camera;
			camera.View = glm::lookAt(eye, target, glm::vec3(0.0f, 1.0f, 0.0f));
			camera.Position = eye;
			camera.NearClip = 0.1f;
			camera.FarClip = 60.0f;
			camera.ViewportWidth = width;
			camera.ViewportHeight = height;
			camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, camera.VerticalFov, camera.OrthographicSize, camera.NearClip, camera.FarClip,
				width, height);
			camera.ClearColor = glm::vec3(0.02f, 0.03f, 0.05f);
			camera.ClearToSkybox = true;
			camera.Entity = UUID(entity);
			return camera;
		}

		// The fixture's quad at `world` drawn with `material` on entity `entity`.
		MeshDrawItem MakeQuad(const glm::mat4& world, AssetHandle material, uint64_t entity, bool castShadows = true)
		{
			return MeshDrawItem{ .World = world, .Mesh = UUID(8910), .Materials = { material }, .CastShadows = castShadows, .Entity = UUID(entity) };
		}

		// A static set of one cell holding `items` (RenderStaticCache's form: no pick id, no previous matrix, the cell's mask the
		// OR of its items'), whose versions follow `version`.
		Ref<const RenderStaticSet> MakeStaticSet(std::span<const MeshDrawItem> items, uint64_t& version)
		{
			Ref<RenderStaticCell> cell = CreateRef<RenderStaticCell>();
			cell->Version = ++version;
			cell->LayerMask = 0;
			for (const MeshDrawItem& item : items)
			{
				MeshDrawItem copy = item;
				copy.PickId = 0;
				copy.PreviousWorld.reset();
				cell->Items.push_back(copy);
				cell->PickTable.push_back(item.Entity);
				cell->LayerMask |= item.LayerMask;
			}
			Ref<RenderStaticSet> set = CreateRef<RenderStaticSet>();
			set->Cells.push_back(cell);
			set->Version = ++version;
			return set;
		}

		// The island seen from `camera`: a floor at y = -1, a red quad (dynamic) and a floor-coloured one (static) standing on it,
		// a calm 3 x 3 m Rectangle water at y = -0.9, and a Sky lit by its sun (shadowed), whose lights it does not drive.
		RenderSnapshot MakeIsland(Test::SceneRendererIntegrationFixture& fixture, const CameraData& camera)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Camera = camera;
			snapshot.PickTable.clear();
			snapshot.Meshes = {
				MakeQuad(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, -4.0f)) * glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f))
						* glm::scale(glm::mat4(1.0f), glm::vec3(6.0f)),
					FloorMaterial, 10, false),
				MakeQuad(glm::translate(glm::mat4(1.0f), glm::vec3(-0.9f, -0.3f, -3.5f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 0.7f, 1.0f)), RedMaterial, 11),
			};
			uint64_t version = 0;
			const std::vector<MeshDrawItem> statics = { MakeQuad(
				glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, -0.4f, -4.5f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.6f)), FloorMaterial, 12) };
			snapshot.StaticSet = MakeStaticSet(statics, version);
			WaterItem water;
			water.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.3f, -0.9f, -2.5f));
			water.Shape = RenderWaterShape::Rectangle;
			water.Size = glm::vec2(3.0f);
			water.Depth = 0.5f;
			water.Entity = UUID(13);
			snapshot.Waters.push_back(water);
			snapshot.Environment.FallbackColor = glm::vec3(0.1f);
			snapshot.Lights.push_back(LightData{ .Type = RenderLightType::Directional,
				.Color = glm::vec3(1.0f, 0.95f, 0.9f),
				.Intensity = 4.0f,
				.Direction = glm::normalize(glm::vec3(0.3f, -1.0f, -0.4f)),
				.LightAngle = 0.53f,
				.CastShadows = true,
				.Entity = UUID(SunEntity) });
			snapshot.Sky.Enabled = true;
			snapshot.Sky.Sun = UUID(SunEntity);
			snapshot.Sky.DriveLights = false;
			ResolveSkyLights(snapshot);
			return snapshot;
		}

		// A raw image over [min, max] scene pixels showing texture view `textureView` (or UiNoTextureView) in `color`.
		UiDrawItem MakeRawImage(const glm::vec2& min, const glm::vec2& max, uint32_t textureView, const glm::vec4& color = glm::vec4(1.0f), uint64_t entity = 700)
		{
			return UiDrawItem{ .Kind = UiDrawKind::RawImage,
				.Entity = UUID(entity),
				.Min = min,
				.Max = max,
				.Color = color,
				.Filter = UiDrawFilter::Point,
				.TextureView = textureView };
		}

		// The target camera's view of the island, `width` x `height`, on `path` at `interval`.
		TextureViewItem MakeTextureView(uint32_t width, uint32_t height, RenderTextureViewPath path, uint32_t interval = 1, uint64_t entity = TargetEntity)
		{
			return TextureViewItem{ .Camera = MakeCamera(glm::vec3(1.8f, 1.2f, 0.5f), glm::vec3(0.0f, -0.6f, -3.5f), width, height, entity),
				.Width = width,
				.Height = height,
				.UpdateInterval = interval,
				.Path = path };
		}

		// What a capture through the texture view's camera renders for `path`: the island seen by it, with the Simple path's
		// post-processing and unshadowed lights for Simple (decision 3G), the snapshot's otherwise.
		RenderSnapshot MakeTargetSnapshot(const RenderSnapshot& island, const TextureViewItem& view)
		{
			RenderSnapshot snapshot = island;
			snapshot.Camera = view.Camera;
			snapshot.Ui = {};
			snapshot.TextureViews.clear();
			if (view.Path == RenderTextureViewPath::Simple)
			{
				snapshot.Post.SsaoEnabled = false;
				snapshot.Post.SsrEnabled = false;
				snapshot.Post.BloomEnabled = false;
				snapshot.Post.AntiAliasing = RenderAntiAliasing::None;
				snapshot.Post.ExposureMode = RenderExposureMode::Manual;
				for (LightData& light : snapshot.Lights)
					light.CastShadows = false;
				snapshot.PlanarReflections.clear();
			}
			return snapshot;
		}

		struct CaptureSetup
		{
			explicit CaptureSetup(Test::HeadlessGpuFixture& gpu)
				: Fixture(gpu, Size, Size)
			{
				PublishAssets(Fixture);
				Result<Scope<ViewportCapture>> created = ViewportCapture::CreateForScenes(gpu.GetDevice(), Fixture.Pipelines(), Fixture.Cache(), Fixture.Assets());
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				Capture = std::move(*created);
			}

			[[nodiscard]] Image Shoot(const RenderSnapshot& snapshot, uint32_t width = Size, uint32_t height = Size)
			{
				const Result<Image> image = Capture->Capture({ .Width = width, .Height = height }, snapshot);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				return *image;
			}

			Test::SceneRendererIntegrationFixture Fixture;
			Scope<ViewportCapture> Capture{};
		};

		// The RGBA8 texels of `image` in [x, x + width) x [y, y + height), row by row.
		std::vector<std::byte> Crop(const Image& image, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
		{
			std::vector<std::byte> texels;
			for (uint32_t row = y; row < y + height; ++row)
			{
				const std::span<const std::byte> line = image.GetRow(row);
				texels.insert(texels.end(), line.begin() + static_cast<ptrdiff_t>(x) * 4, line.begin() + static_cast<ptrdiff_t>(x + width) * 4);
			}
			return texels;
		}

		// Whether every texel of `image` outside [x, x + width) x [y, y + height) equals `other`'s.
		bool EqualOutside(const Image& image, const Image& other, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
		{
			for (uint32_t row = 0; row < image.Height; ++row)
			{
				for (uint32_t column = 0; column < image.Width; ++column)
				{
					if (column >= x && column < x + width && row >= y && row < y + height)
						continue;
					for (size_t channel = 0; channel < 4; ++channel)
					{
						if (Test::SceneRendererIntegrationFixture::Channel(image, column, row, channel)
							!= Test::SceneRendererIntegrationFixture::Channel(other, column, row, channel))
							return false;
					}
				}
			}
			return true;
		}

		// How two RGBA8 texel lists differ: "equal", or how many texels differ, by how much at most and where first.
		std::string DescribeDifference(const std::vector<std::byte>& actual, const std::vector<std::byte>& expected, uint32_t width)
		{
			if (actual.size() != expected.size())
				return std::format("{} bytes against {}", actual.size(), expected.size());
			size_t differing = 0;
			int largest = 0;
			size_t first = actual.size();
			for (size_t index = 0; index < actual.size(); ++index)
			{
				const int difference = std::abs(std::to_integer<int>(actual[index]) - std::to_integer<int>(expected[index]));
				if (difference == 0)
					continue;
				if (first == actual.size())
					first = index;
				largest = std::max(largest, difference);
				++differing;
			}
			if (differing == 0)
				return "equal";
			const size_t texel = first / 4;
			return std::format("{} of {} channels differ, by at most {}, first at ({}, {}) channel {}", differing, actual.size(), largest, texel % width, texel / width,
				first % 4);
		}

		// Renders `snapshot` once into the fixture's renderer with a new frame index, returning Render's status.
		Status RenderStatus(GraphicsDevice& device, Test::SceneRendererIntegrationFixture& fixture, RenderSnapshot& snapshot)
		{
			snapshot.FrameIndex += 1;
			Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
			REQUIRE(list.has_value());
			(*list)->open();
			Status rendered = fixture.Renderer().Render(**list, snapshot);
			(*list)->close();
			fixture.Renderer().OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(**list));
			return rendered;
		}

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("TextureViews: a texture view renders on its interval's renders, staggered by slot")
		{
			// Interval 1 renders every render.
			for (uint64_t render = 0; render < 8; ++render)
				CHECK(IsTextureViewDue(render, 0, 1));
			// Interval 4: slot 0 on renders 0, 4, 8; slot 1 on 3, 7, 11; slot 2 on 2, 6, 10; slot 3 on 1, 5, 9: one render in four
			// each, never two slots of one interval on the same render.
			const auto dueRenders = [](uint32_t slot, uint32_t interval)
			{
				std::vector<uint64_t> renders;
				for (uint64_t render = 0; render < 12; ++render)
				{
					if (IsTextureViewDue(render, slot, interval))
						renders.push_back(render);
				}
				return renders;
			};
			CHECK(dueRenders(0, 4) == std::vector<uint64_t>{ 0, 4, 8 });
			CHECK(dueRenders(1, 4) == std::vector<uint64_t>{ 3, 7, 11 });
			CHECK(dueRenders(2, 4) == std::vector<uint64_t>{ 2, 6, 10 });
			CHECK(dueRenders(3, 4) == std::vector<uint64_t>{ 1, 5, 9 });
			for (uint64_t render = 0; render < 12; ++render)
			{
				uint32_t slots = 0;
				for (uint32_t slot = 0; slot < MaxTextureViewsPerView; ++slot)
					slots += IsTextureViewDue(render, slot, 4) ? 1U : 0U;
				CHECK(slots == 1);
			}
			// The largest interval, and an interval of 0 read as 1.
			CHECK(dueRenders(0, MaxTextureViewInterval) == std::vector<uint64_t>{ 0 });
			CHECK(IsTextureViewDue(59, 1, MaxTextureViewInterval));
			CHECK(IsTextureViewDue(5, 2, 0));
			CHECK(MaxTextureViewsPerView == 4);
		}
	}

	TEST_SUITE(Test::GpuSuite)
	{
		// The island's view shows its target camera's texture view over the whole view at 1:1, so a capture of the view is the
		// texture view's image: for Simple, equal to a capture through the target camera with the Simple path's post and
		// unshadowed lights; for Full (TAA, GTAO, bloom and auto-exposure, which the capture's warm-up resolves), equal to a plain
		// capture through it.
		TEST_CASE("TextureViews: a texture view's image equals a capture through its camera" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				CaptureSetup setup(gpu);
				for (const RenderTextureViewPath path : { RenderTextureViewPath::Simple, RenderTextureViewPath::Full })
				{
					CAPTURE(static_cast<int>(path));
					RenderSnapshot island = MakeIsland(setup.Fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
					if (path == RenderTextureViewPath::Full)
					{
						island.Post.SsaoEnabled = true;
						island.Post.BloomEnabled = true;
						island.Post.AntiAliasing = RenderAntiAliasing::Taa;
						island.Post.ExposureMode = RenderExposureMode::Auto;
					}
					const TextureViewItem view = MakeTextureView(Size, Size, path, 4);
					RenderSnapshot shown = island;
					shown.TextureViews.push_back(view);
					shown.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(static_cast<float>(Size)), 0));
					const Image viewed = setup.Shoot(shown);
					const Image captured = setup.Shoot(MakeTargetSnapshot(island, view));
					const std::string difference = DescribeDifference(viewed.Pixels, captured.Pixels, Size);
					CHECK_MESSAGE(difference == "equal", difference);
					// The island's own view differs: the image is the target camera's.
					CHECK(setup.Shoot(island).Pixels != viewed.Pixels);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// A 32 x 32 texture view shown by a raw image of the same size at (16, 8): the texels there are a capture's through its
		// camera at 32 x 32, unchanged by the copy into its sRGB image and the Ldr quad's decode and encode; the rest of the view
		// is the view's own.
		TEST_CASE("TextureViews: a raw image of a texture view at 1:1 reads back its texels unchanged" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				CaptureSetup setup(gpu);
				const RenderSnapshot island = MakeIsland(setup.Fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
				const TextureViewItem view = MakeTextureView(32, 32, RenderTextureViewPath::Simple);
				RenderSnapshot shown = island;
				shown.TextureViews.push_back(view);
				shown.Ui.Items.push_back(MakeRawImage(glm::vec2(16.0f, 8.0f), glm::vec2(48.0f, 40.0f), 0));
				const Image viewed = setup.Shoot(shown);
				const Image target = setup.Shoot(MakeTargetSnapshot(island, view), 32, 32);
				const std::string difference = DescribeDifference(Crop(viewed, 16, 8, 32, 32), target.Pixels, 32);
				CHECK_MESSAGE(difference == "equal", difference);
				CHECK(EqualOutside(viewed, setup.Shoot(island), 16, 8, 32, 32));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// The view's camera draws the Default layer only. Items on layer 1 (mask 2), a dynamic quad and a static one (its cell
		// mixed with a Default item) standing in the sun over the floor, a sprite, a world text, a screen text, a water and a
		// World canvas, draw in no pass and cast no shadow: the image is the one without them, exactly. A camera of every layer
		// draws them. (The tilemaps, particles, terrains, selection, wireframe, a water's planar reflection and the Underwater
		// pass have their cases in their own files: the W52.2 review's finding 3.)
		TEST_CASE("TextureViews: an entity on a layer the camera leaves out draws in no pass and casts no shadow in its view" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				constexpr uint32_t Minimap = 1U << 1;
				RenderSnapshot without = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
				without.Waters.clear();
				without.Camera.LayerMask = DefaultRenderLayerMask;
				uint64_t version = 100;
				const MeshDrawItem kept = without.StaticSet->Cells[0]->Items[0];
				RenderSnapshot with = without;
				MeshDrawItem dynamicIcon = MakeQuad(glm::translate(glm::mat4(1.0f), glm::vec3(0.4f, 0.4f, -3.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.4f)), RedMaterial, 20);
				dynamicIcon.LayerMask = Minimap;
				with.Meshes.push_back(dynamicIcon);
				MeshDrawItem staticIcon = MakeQuad(glm::translate(glm::mat4(1.0f), glm::vec3(-0.3f, 0.6f, -4.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.4f)), RedMaterial, 21);
				staticIcon.LayerMask = Minimap;
				const std::vector<MeshDrawItem> statics = { kept, staticIcon };
				with.StaticSet = MakeStaticSet(statics, version);
				with.Sprites.push_back(SpriteItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(-0.5f, 0.2f, -2.5f)), .Color = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f), .PixelsPerUnit = 32.0f, .Entity = UUID(22), .LayerMask = Minimap });
				with.Texts.push_back(TextItem{ .Text = "ICON", .Size = 40.0f, .Space = RenderTextSpace::World, .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -2.0f)), .Entity = UUID(23), .LayerMask = Minimap });
				with.Texts.push_back(TextItem{ .Text = "HUD", .Size = 400.0f, .Space = RenderTextSpace::Screen, .Entity = UUID(27), .LayerMask = Minimap });
				WaterItem water;
				water.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.3f, -0.9f, -2.5f));
				water.Shape = RenderWaterShape::Rectangle;
				water.Size = glm::vec2(3.0f);
				water.Depth = 0.5f;
				water.Entity = UUID(24);
				water.LayerMask = Minimap;
				with.Waters.push_back(water);
				with.Ui.WorldCanvases.push_back(UiWorldCanvas{ .Canvas = UUID(25), .Size = glm::uvec2(100), .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.5f, 0.0f, -2.5f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.005f, -0.005f, 1.0f)), .LayerMask = Minimap });
				with.Ui.Items.push_back(UiDrawItem{ .Kind = UiDrawKind::Image, .Entity = UUID(26), .Min = glm::vec2(0.0f), .Max = glm::vec2(100.0f), .Color = Magenta, .WorldCanvas = 0 });
				const Image reference = fixture.Render(without);
				const Image filtered = fixture.Render(with);
				const std::string difference = DescribeDifference(filtered.Pixels, reference.Pixels, Size);
				CHECK_MESSAGE(difference == "equal", difference);
				const RenderStats stats = fixture.Renderer().GetRenderStats();
				CHECK(stats.WaterSurfaces == 0);
				CHECK(stats.Underwater == false);
				// Every layer: they draw (the world text with the font placeholder, the fixture having no Default font).
				const Test::ExpectLog font(LogLevel::Error, "the Default font cannot be loaded");
				RenderSnapshot all = with;
				all.Camera.LayerMask = AllRenderLayers;
				const Image unfiltered = fixture.Render(all);
				CHECK(unfiltered.Pixels != reference.Pixels);
				CHECK(fixture.Renderer().GetRenderStats().WaterSurfaces == 1);
				// The Minimap layer alone: only the icons, the water and the canvas draw (the floor and the quads do not).
				RenderSnapshot icons = with;
				icons.Camera.LayerMask = Minimap;
				static_cast<void>(fixture.Render(icons));
				CHECK(fixture.Renderer().GetRenderStats().VisibleMeshes == 2);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// The lead's three conditions on the static shadow filter (ADR 0071's W52.2 record): a spot light over the island's static
		// cell, whose map M29's cache keeps while its view continues its history. A left-out caster leaves the map cached as long
		// as nothing changes; when its layer joins the view's (a new cell version), the map re-renders, equal to a render without
		// the cache; and when it leaves again, once more.
		TEST_CASE("TextureViews: a static spot shadow stays cached while a left-out caster's layer stays out, and re-renders when it joins the view"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				constexpr uint32_t Minimap = 1U << 1;
				RenderSnapshot base = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
				base.Sky = {};
				base.Lights = { LightData{ .Type = RenderLightType::Spot,
					.Intensity = 2.0f,
					.Position = glm::vec3(0.0f, 2.0f, -4.0f),
					.Direction = glm::vec3(0.0f, -1.0f, 0.0f),
					.Range = 6.0f,
					.InnerConeAngle = 30.0f,
					.OuterConeAngle = 40.0f,
					.SourceRadius = 0.0f,
					.CastShadows = true,
					.Entity = UUID(102) } };
				base.Camera.LayerMask = DefaultRenderLayerMask;
				uint64_t version = 200;
				MeshDrawItem kept = base.StaticSet->Cells[0]->Items[0];
				MeshDrawItem icon = MakeQuad(glm::translate(glm::mat4(1.0f), glm::vec3(-0.2f, 0.5f, -4.0f)) * glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f))
						* glm::scale(glm::mat4(1.0f), glm::vec3(0.5f)),
					RedMaterial, 30);
				icon.LayerMask = Minimap;
				std::vector<MeshDrawItem> statics = { kept, icon };
				base.StaticSet = MakeStaticSet(statics, version);
				const auto history = [](RenderSnapshot& snapshot, bool continues)
				{
					snapshot.Camera.PreviousViewProjection = continues ? std::optional<glm::mat4>(snapshot.Camera.Projection * snapshot.Camera.View) : std::nullopt;
				};
				history(base, false);
				static_cast<void>(fixture.Render(base));
				history(base, true);
				++base.FrameIndex;
				static_cast<void>(fixture.Render(base));
				CHECK(fixture.Renderer().GetRenderStats().CachedSpotShadows == 1);
				// Nothing changed: cached.
				++base.FrameIndex;
				static_cast<void>(fixture.Render(base));
				CHECK(fixture.Renderer().GetRenderStats().CachedSpotShadows == 1);
				// The left-out caster's layer joins the view's: its map draws again, as a render without the cache draws it.
				RenderSnapshot joined = base;
				statics[1].LayerMask = DefaultRenderLayerMask;
				joined.StaticSet = MakeStaticSet(statics, version);
				++joined.FrameIndex;
				const Image redrawn = fixture.Render(joined);
				CHECK(fixture.Renderer().GetRenderStats().CachedSpotShadows == 0);
				history(joined, false);
				++joined.FrameIndex;
				CHECK(fixture.Render(joined).Pixels == redrawn.Pixels);
				history(joined, true);
				++joined.FrameIndex;
				static_cast<void>(fixture.Render(joined));
				CHECK(fixture.Renderer().GetRenderStats().CachedSpotShadows == 1);
				// It leaves the view's layers again: drawn again, then cached.
				RenderSnapshot left = base;
				left.FrameIndex = joined.FrameIndex + 1;
				history(left, true);
				const Image leftImage = fixture.Render(left);
				CHECK(fixture.Renderer().GetRenderStats().CachedSpotShadows == 0);
				++left.FrameIndex;
				static_cast<void>(fixture.Render(left));
				CHECK(fixture.Renderer().GetRenderStats().CachedSpotShadows == 1);
				// Its layer moves among the left-out layers (a new cell version): nothing the view draws changes, so the map stays
				// cached and the image is the same.
				statics[1].LayerMask = 1U << 2;
				RenderSnapshot other = left;
				other.StaticSet = MakeStaticSet(statics, version);
				++other.FrameIndex;
				CHECK(fixture.Render(other).Pixels == leftImage.Pixels);
				CHECK(fixture.Renderer().GetRenderStats().CachedSpotShadows == 1);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Six frames of a moving camera with TAA and auto-exposure, once with a Full texture view (its own TAA and exposure) in a
		// 16 x 16 raw image at the top-left corner and once without (the raw image's Color there): every texel outside the raw
		// image is the same in both, frame by frame.
		TEST_CASE("TextureViews: a texture view leaves its view's TAA and exposure history unchanged" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				const auto run = [&fixture](bool textureView)
				{
					std::vector<Image> images;
					RenderViewHistory history;
					for (uint32_t frame = 0; frame < 6; ++frame)
					{
						const float x = 0.05f * static_cast<float>(frame);
						RenderSnapshot snapshot = MakeIsland(fixture, MakeCamera(glm::vec3(x, 0.3f, 1.5f), glm::vec3(x, -0.5f, -3.5f), Size, Size, 1));
						snapshot.Post.AntiAliasing = RenderAntiAliasing::Taa;
						snapshot.Post.ExposureMode = RenderExposureMode::Auto;
						snapshot.FrameIndex = 100 + frame;
						if (textureView)
							snapshot.TextureViews.push_back(MakeTextureView(16, 16, RenderTextureViewPath::Full));
						snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(16.0f), textureView ? 0U : UiNoTextureView, Magenta));
						history.Apply(snapshot, 1.0f / 30.0f);
						images.push_back(fixture.Render(snapshot));
					}
					return images;
				};
				const std::vector<Image> with = run(true);
				CHECK(fixture.Renderer().GetRenderStats().TextureViews == 1);
				const std::vector<Image> without = run(false);
				for (size_t frame = 0; frame < with.size(); ++frame)
				{
					CAPTURE(frame);
					CHECK(EqualOutside(with[frame], without[frame], 0, 0, 16, 16));
				}
				// The raw image itself shows the texture view, not its Color.
				CHECK(Crop(with.back(), 0, 0, 16, 16) != Crop(without.back(), 0, 0, 16, 16));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// A texture view at interval 4 in a view that continues its history: the first render draws it (it has no image yet),
		// the next three keep its image while the target camera turns (the raw image's texels unchanged, counted as skipped),
		// and the fourth draws it again.
		TEST_CASE("TextureViews: a view keeps a texture view's image between its interval's renders" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderViewHistory history;
				std::vector<std::vector<std::byte>> shown;
				for (uint32_t frame = 0; frame < 5; ++frame)
				{
					RenderSnapshot snapshot = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
					TextureViewItem view = MakeTextureView(32, 32, RenderTextureViewPath::Simple, 4);
					const float turn = 0.4f * static_cast<float>(frame);
					view.Camera.View = glm::lookAt(view.Camera.Position, glm::vec3(turn, -0.6f, -3.5f), glm::vec3(0.0f, 1.0f, 0.0f));
					snapshot.TextureViews.push_back(view);
					snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(32.0f), 0));
					snapshot.FrameIndex = 200 + frame;
					history.Apply(snapshot, 1.0f / 60.0f);
					shown.push_back(Crop(fixture.Render(snapshot), 0, 0, 32, 32));
					const RenderStats stats = fixture.Renderer().GetRenderStats();
					const bool due = frame == 0 || frame == 4;
					CAPTURE(frame);
					CHECK(stats.TextureViews == (due ? 1U : 0U));
					CHECK(stats.SkippedTextureViews == (due ? 0U : 1U));
					CHECK(stats.DroppedTextureViews == 0);
					CHECK(stats.TextureViewCameras == std::vector<UUID>{ UUID(TargetEntity) });
					CHECK((Test::SceneRendererIntegrationFixture::FindPass(stats, "TextureView0") != nullptr) == due);
				}
				CHECK(shown[1] == shown[0]);
				CHECK(shown[2] == shown[0]);
				CHECK(shown[3] == shown[0]);
				CHECK(shown[4] != shown[0]);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Phase 11's setup (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 3; Skerries' S07): a texture view at
		// interval 4, each render's submission retired before the next, so every render reads back the timings of the render the
		// frames in flight before it. Every render that draws the view has its TextureView0 row, whose own GPU time is the
		// timed frame's (available only when that frame drew the view too), and whose last GPU sample is the last timed frame
		// that drew it, a measured time; the frame's GPU sum (Application.GetStats' GpuMilliseconds) adds only the timed frame's.
		TEST_CASE("TextureViews: a texture view at an interval of 4 keeps the GPU time of the last frame that rendered it in its row" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderViewHistory history;
				constexpr uint64_t FirstFrame = 300;
				constexpr uint32_t Interval = 4;
				const uint32_t framesInFlight = gpu.GetDevice().GetFramesInFlight();
				std::vector<uint64_t> drawn;
				uint32_t staleRows = 0;
				for (uint32_t render = 0; render < 13; ++render)
				{
					RenderSnapshot snapshot = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
					snapshot.TextureViews.push_back(MakeTextureView(32, 32, RenderTextureViewPath::Simple, Interval));
					snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(32.0f), 0));
					snapshot.FrameIndex = FirstFrame + render;
					history.Apply(snapshot, 1.0f / 60.0f);
					fixture.Submit(snapshot);
					gpu.GetDevice().WaitForIdle();
					const RenderStats stats = fixture.Renderer().GetRenderStats();
					const bool due = render % Interval == 0;
					CAPTURE(render);
					CHECK(stats.TextureViews == (due ? 1U : 0U));
					const RenderPassStats* row = Test::SceneRendererIntegrationFixture::FindPass(stats, "TextureView0");
					REQUIRE((row != nullptr) == due);
					if (due)
						drawn.push_back(snapshot.FrameIndex);
					if (row == nullptr || !stats.GpuAvailable)
						continue;
					// The timed frame is the render the frames in flight before this one.
					CHECK(stats.GpuFrameIndex == snapshot.FrameIndex - framesInFlight);
					const bool timedDrew = std::find(drawn.begin(), drawn.end(), stats.GpuFrameIndex) != drawn.end();
					CHECK(row->GpuAvailable == timedDrew);
					// The last frame that drew the view and was timed.
					uint64_t expected = 0;
					for (const uint64_t frame : drawn)
						if (frame <= stats.GpuFrameIndex)
							expected = frame;
					REQUIRE(expected != 0);
					CHECK(row->LastGpuAvailable);
					CHECK(row->LastGpuFrameIndex == expected);
					CHECK(row->LastGpuMilliseconds > 0.0);
					if (row->GpuAvailable)
						CHECK(row->GpuMilliseconds == row->LastGpuMilliseconds);
					else
						++staleRows;
					ScriptPerformanceStats readout;
					AddRenderStatistics(readout, stats);
					double timed = 0.0;
					for (const RenderPassStats& pass : stats.Passes)
						if (pass.GpuAvailable)
							timed += pass.GpuMilliseconds;
					CHECK(readout.GpuMilliseconds == timed);
				}
				// With the frames in flight not a multiple of 4 (2 by default), no timed frame drew the view: each render after the
				// first that draws it (4, 8 and 12) reads its GPU time from the last sample alone.
				if (framesInFlight % Interval != 0)
					CHECK(staleRows == 3);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Five target cameras, each shown by a raw image: the first four take the slots and render; the fifth is dropped
		// (logged once per view), and its raw image draws its Color.
		TEST_CASE("TextureViews: a view renders at most four texture views, and a raw image past the cap draws its colour" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot snapshot = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
				std::vector<UUID> cameras;
				for (uint32_t index = 0; index < 5; ++index)
				{
					snapshot.TextureViews.push_back(MakeTextureView(16, 16, RenderTextureViewPath::Simple, 1, 60 + index));
					const float x = 12.0f * static_cast<float>(index);
					snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(x, 0.0f), glm::vec2(x + 12.0f, 12.0f), index, index < MaxTextureViewsPerView ? glm::vec4(1.0f) : Magenta, 700 + index));
					if (index < MaxTextureViewsPerView)
						cameras.push_back(UUID(60 + index));
				}
				Image image;
				{
					const Test::ExpectLog dropped(LogLevel::Warn, "beyond the view's 4 are not rendered");
					image = fixture.Render(snapshot);
					++snapshot.FrameIndex;
					static_cast<void>(fixture.Render(snapshot));
					CHECK(dropped.GetMatchCount() == 1);
				}
				const RenderStats stats = fixture.Renderer().GetRenderStats();
				CHECK(stats.TextureViews == 4);
				CHECK(stats.DroppedTextureViews == 1);
				CHECK(stats.TextureViewCameras == cameras);
				for (uint32_t x = 48; x < 60; ++x)
				{
					for (uint32_t y = 0; y < 12; ++y)
					{
						CHECK(Test::SceneRendererIntegrationFixture::Channel(image, x, y, 0) == 255);
						CHECK(Test::SceneRendererIntegrationFixture::Channel(image, x, y, 1) == 0);
						CHECK(Test::SceneRendererIntegrationFixture::Channel(image, x, y, 2) == 255);
					}
				}
				// The four slots show their images, not their Color.
				for (uint32_t x = 6; x < 48; x += 12)
				{
					CAPTURE(x);
					const bool magenta = Test::SceneRendererIntegrationFixture::Channel(image, x, 6, 0) == 255 && Test::SceneRendererIntegrationFixture::Channel(image, x, 6, 1) == 0
						&& Test::SceneRendererIntegrationFixture::Channel(image, x, 6, 2) == 255;
					CHECK_FALSE(magenta);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// A World canvas filling the target camera's view holds a raw image of that camera's own texture view: in the view, a
		// Screen raw image shows the texture view, whose image is the canvas's raw image's Color (no recursion).
		TEST_CASE("TextureViews: a raw image inside a texture view draws its colour" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot snapshot = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
				TextureViewItem view = MakeTextureView(32, 32, RenderTextureViewPath::Simple);
				view.Camera = MakeCamera(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f), 32, 32, TargetEntity);
				snapshot.TextureViews.push_back(view);
				// A 2 x 2 m canvas 0.5 m in front of the target camera, wider than its view.
				snapshot.Ui.WorldCanvases.push_back(UiWorldCanvas{ .Canvas = UUID(80), .Size = glm::uvec2(200), .World = glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 1.0f, -0.5f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.01f, -0.01f, 1.0f)) });
				UiDrawItem inner = MakeRawImage(glm::vec2(0.0f), glm::vec2(200.0f), 0, Magenta, 81);
				inner.WorldCanvas = 0;
				snapshot.Ui.Items.push_back(inner);
				snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(32.0f), 0, glm::vec4(1.0f), 82));
				const Image image = fixture.Render(snapshot);
				CHECK(fixture.Renderer().GetRenderStats().TextureViews == 1);
				for (const glm::uvec2 texel : { glm::uvec2(2, 2), glm::uvec2(16, 16), glm::uvec2(29, 30) })
				{
					CAPTURE(texel.x);
					CAPTURE(texel.y);
					CHECK(Test::SceneRendererIntegrationFixture::Channel(image, texel.x, texel.y, 0) == 255);
					CHECK(Test::SceneRendererIntegrationFixture::Channel(image, texel.x, texel.y, 1) == 0);
					CHECK(Test::SceneRendererIntegrationFixture::Channel(image, texel.x, texel.y, 2) == 255);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// With auto-exposure, a Simple texture view of the same mid-grey floor is darker in a view whose camera faces a bright
		// emitter (a low adapted exposure) than in one facing away from it; with Manual exposure the two are the same.
		TEST_CASE("TextureViews: a Simple texture view is exposed by its view's adapted exposure" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				CaptureSetup setup(gpu);
				const auto shoot = [&setup](const glm::vec3& target, RenderExposureMode mode)
				{
					RenderSnapshot snapshot = MakeIsland(setup.Fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), target, Size, Size, 1));
					snapshot.Post.ExposureMode = mode;
					snapshot.Meshes.push_back(MakeQuad(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.3f, 3.5f)), BrightMaterial, 90, false));
					snapshot.TextureViews.push_back(MakeTextureView(16, 16, RenderTextureViewPath::Simple));
					snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(16.0f), 0));
					const Image image = setup.Shoot(snapshot);
					double sum = 0.0;
					for (uint32_t y = 0; y < 16; ++y)
					{
						for (uint32_t x = 0; x < 16; ++x)
							sum += Test::SceneRendererIntegrationFixture::Channel(image, x, y, 1);
					}
					return sum / 256.0;
				};
				const glm::vec3 towardEmitter(0.0f, 0.3f, 3.5f);
				const glm::vec3 awayFromIt(0.0f, -0.5f, -3.5f);
				const double brightView = shoot(towardEmitter, RenderExposureMode::Auto);
				const double darkView = shoot(awayFromIt, RenderExposureMode::Auto);
				INFO("bright view " << brightView << ", dark view " << darkView);
				CHECK(brightView < darkView);
				CHECK(shoot(towardEmitter, RenderExposureMode::Manual) == shoot(awayFromIt, RenderExposureMode::Manual));
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// The recreation protocol (Test::RunDeviceLossTest): the island with a Simple and a Full texture view renders the same
		// bytes after a loss, its unregistered children released with its state and created again by its next render.
		TEST_CASE("TextureViews: a texture view scene renders the same bytes after a device loss" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
			PublishAssets(fixture);
			RenderSnapshot snapshot = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
			snapshot.TextureViews.push_back(MakeTextureView(32, 32, RenderTextureViewPath::Simple));
			snapshot.TextureViews.push_back(MakeTextureView(16, 16, RenderTextureViewPath::Full, 1, TargetEntity + 1));
			snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(32.0f), 0));
			snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(40.0f), glm::vec2(56.0f), 1));
			Test::DeviceLossTest test;
			test.Owners = { "SceneRendererPipelines", "SceneRenderer" };
			test.Use = [&device, &fixture, &snapshot]() -> Result<std::vector<std::byte>>
			{
				std::vector<std::byte> pixels;
				for (uint32_t slot = 0; slot < device.GetFramesInFlight(); ++slot)
				{
					snapshot.FrameIndex += 1;
					ENGINE_TRY_ASSIGN(nvrhi::CommandListHandle list, device.CreateCommandList());
					list->open();
					const Status rendered = fixture.Renderer().Render(*list, snapshot);
					list->close();
					fixture.Renderer().OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(*list));
					ENGINE_TRY(rendered);
					if (fixture.Renderer().GetRenderStats().TextureViews != 2)
						return MakeError(ErrorCode::InvalidState, "the texture views were not drawn");
					nvrhi::ITexture* image = fixture.Renderer().GetFinalTexture();
					if (image == nullptr)
						return MakeError(ErrorCode::InvalidState, "the renderer has no final texture");
					Readback readback(device);
					ENGINE_TRY_ASSIGN(Image read, readback.ReadTexture(*image));
					pixels = std::move(read.Pixels);
				}
				return pixels;
			};
			// The view's and its children's targets reach their steady state in their pools first.
			for (uint32_t warmUp = 0; warmUp <= RenderTargetPool::DefaultKeepFrames; ++warmUp)
			{
				const Result<std::vector<std::byte>> steady = test.Use();
				REQUIRE_MESSAGE(steady.has_value(), steady.error().ToString());
			}
			const Result<Test::DeviceLossReport> report = Test::RunDeviceLossTest(gpu, test);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
		}

		// The texture view's image cannot be created (an out-of-memory texture): the render falls back (the raw image draws its
		// Color, the texture view counted as dropped) and returns the error, which its host trims for; the next render draws it.
		TEST_CASE("TextureViews: a texture view that runs out of memory falls back for the render, which returns the error" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				RenderSnapshot snapshot = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
				RenderSnapshot plain = snapshot;
				plain.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(24.0f), UiNoTextureView, Magenta));
				const Image fallback = fixture.Render(plain);
				snapshot.TextureViews.push_back(MakeTextureView(24, 24, RenderTextureViewPath::Simple));
				snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(24.0f), 0, Magenta));
				Status rendered;
				{
					const Test::TextureCreationFails fails(device, [](const nvrhi::TextureDesc& desc)
					{
						return desc.format == nvrhi::Format::SRGBA8_UNORM && desc.width == 24 && desc.height == 24;
					});
					rendered = RenderStatus(device, fixture, snapshot);
					CHECK(fails.GetFailedCount() == 1);
				}
				REQUIRE_FALSE(rendered.has_value());
				CHECK(rendered.error().GetCode() == ErrorCode::Gpu);
				const RenderStats failed = fixture.Renderer().GetRenderStats();
				CHECK(failed.TextureViews == 0);
				CHECK(failed.DroppedTextureViews == 1);
				CHECK(Test::SceneRendererIntegrationFixture::FindPass(failed, "TextureView0") == nullptr);
				CHECK(fixture.Read().Pixels == fallback.Pixels);

				const Status recovered = RenderStatus(device, fixture, snapshot);
				CHECK(recovered.has_value());
				CHECK(fixture.Renderer().GetRenderStats().TextureViews == 1);
				CHECK(fixture.Read().Pixels != fallback.Pixels);
			}
			device.RunGarbageCollection();
		}

		// A capture renders every texture view on every warm-up render (TextureViewsEveryRender): two captures of the island with
		// a Full texture view (TAA and auto-exposure) are byte-identical, at interval 1 or 7, and after the view's renderer drew
		// another scene between them.
		TEST_CASE("ViewportCapture: two captures of a texture view scene are byte-identical whatever the interval" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				CaptureSetup setup(gpu);
				const auto scene = [&setup](uint32_t interval)
				{
					RenderSnapshot snapshot = MakeIsland(setup.Fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
					snapshot.Post.AntiAliasing = RenderAntiAliasing::Taa;
					snapshot.Post.ExposureMode = RenderExposureMode::Auto;
					snapshot.TextureViews.push_back(MakeTextureView(32, 32, RenderTextureViewPath::Full, interval));
					snapshot.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(32.0f), 0));
					return snapshot;
				};
				const Image first = setup.Shoot(scene(1));
				const Image second = setup.Shoot(scene(7));
				CHECK(first.Pixels == second.Pixels);
				RenderSnapshot other = scene(7);
				other.TextureViews[0].Camera = MakeCamera(glm::vec3(-2.0f, 2.0f, 0.0f), glm::vec3(0.0f), 32, 32, TargetEntity);
				CHECK(setup.Shoot(other).Pixels != first.Pixels);
				CHECK(setup.Shoot(scene(7)).Pixels == first.Pixels);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F; S07's round minimap): a raw image of a texture view
		// over [16, 48) x [8, 40) under an Ellipse mask over the same square draws the view's image inside the inscribed circle,
		// exactly the unmasked image's pixels there, and leaves the island's own pixels outside it, in the square's corners.
		TEST_CASE("TextureViews: a texture view under an Ellipse mask draws only inside it" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				CaptureSetup setup(gpu);
				const RenderSnapshot island = MakeIsland(setup.Fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
				RenderSnapshot shown = island;
				shown.TextureViews.push_back(MakeTextureView(32, 32, RenderTextureViewPath::Simple));
				shown.Ui.Items.push_back(MakeRawImage(glm::vec2(16.0f, 8.0f), glm::vec2(48.0f, 40.0f), 0));
				const Image unmasked = setup.Shoot(shown);
				shown.Ui.Masks.push_back(UiDrawMask{ .Element = UUID(0x58), .Shape = UiDrawMaskShape::Ellipse, .Min = glm::vec2(16.0f, 8.0f), .Max = glm::vec2(48.0f, 40.0f) });
				shown.Ui.Items.back().Mask = 0;
				const Image round = setup.Shoot(shown);
				const Image plain = setup.Shoot(island);
				for (uint32_t y = 8; y < 40; ++y)
				{
					for (uint32_t x = 16; x < 48; ++x)
					{
						CAPTURE(x);
						CAPTURE(y);
						const double distance = std::sqrt((x + 0.5 - 32.0) * (x + 0.5 - 32.0) + (y + 0.5 - 24.0) * (y + 0.5 - 24.0)) - 16.0;
						const Image& expected = distance < -1.0 ? unmasked : plain;
						if (std::abs(distance) <= 1.0)
							continue;
						for (size_t channel = 0; channel < 3; ++channel)
							CHECK(Test::SceneRendererIntegrationFixture::Channel(round, x, y, channel) == Test::SceneRendererIntegrationFixture::Channel(expected, x, y, channel));
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decisions 3B and 3D; Skerries' S06, its Deform spike): a
		// scatter of 26,760 instances appears in a view whose texture view is due on that render (as a minimap due on an island's
		// swap). The view prepares the scatter's cells in its Prepare stage, and its child, which renders in the view's Deform
		// stage over the same cache, maps them and prepares none: the view's counters, its child render's included, count the
		// scatter's items once and its cells twice; the next render prepares nothing.
		TEST_CASE("TextureViews: a texture view's child prepares no static cell its parent prepared" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Size, Size);
				PublishAssets(fixture);
				constexpr AssetHandle Scatter{ 0x5952000000000010ull };
				constexpr uint32_t Columns = 223;
				constexpr uint32_t Rows = 120; // 26,760 instances
				FoliageData foliage;
				foliage.Layers.resize(1);
				for (uint32_t row = 0; row < Rows; ++row)
				{
					for (uint32_t column = 0; column < Columns; ++column)
					{
						FoliageInstance instance;
						instance.Position = glm::vec3(-56.0f + 0.5f * static_cast<float>(column), 0.0f, -3.0f - 0.5f * static_cast<float>(row));
						instance.Rotation = EncodeFoliageRotation(glm::dquat(1.0, 0.0, 0.0, 0.0));
						instance.Scale = 0.1f;
						foliage.Layers[0].push_back(instance);
					}
				}
				CanonicalizeFoliageData(foliage);
				fixture.Assets().Publish(Scatter, CreateRef<FoliageData>(foliage));
				FoliageItem scatter{ .Entity = UUID(0x5952), .Instances = Scatter, .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, 0.0f)), .Layers = {} };
				scatter.Layers.push_back(FoliageLayerItem{ .Mesh = BuiltinAssetHandles::CubeMesh, .Materials = { RedMaterial }, .CastShadows = true, .ReceiveShadows = true, .Distance = {} });

				RenderSnapshot island = MakeIsland(fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
				island.TextureViews.push_back(MakeTextureView(32, 32, RenderTextureViewPath::Simple, 1));
				island.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(32.0f), 0));
				island.FrameIndex = 400;
				static_cast<void>(fixture.Render(island));
				RenderSnapshot scattered = island;
				scattered.Foliage.push_back(scatter);
				scattered.FrameIndex = 401;
				static_cast<void>(fixture.Render(scattered));
				const RenderStats appeared = fixture.Renderer().GetRenderStats();
				CHECK(appeared.TextureViews == 1);
				CHECK(appeared.FoliageInstances == Columns * Rows);
				REQUIRE(appeared.FoliageCells > 0);
				CHECK(appeared.StaticItemsPrepared == Columns * Rows);
				CHECK(appeared.StaticCellsPrepared == 2 * appeared.FoliageCells);
				scattered.FrameIndex = 402;
				static_cast<void>(fixture.Render(scattered));
				CHECK(fixture.Renderer().GetRenderStats().StaticCellsPrepared == 0);
				CHECK(fixture.Renderer().GetRenderStats().StaticItemsPrepared == 0);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3J): a texture view whose camera is far from its
		// parent's origin renders its own snapshot, extracted at its own origin, with the slot's own history. The island moved
		// 99,840 m along +X and seen from the origin there (its static quad's absolute translation exact, its render-space data
		// and its anchor home's), with a bright marker 1.5 m before the view's camera that only the own snapshot holds (the W68.2
		// review's finding 3: so a renderer that drew the parent's snapshot instead shows), draws the image of a near view of the
		// island with the marker byte for byte, and not the near view's without it, on the Simple path and on the Full one (TAA,
		// GTAO, bloom and auto-exposure through a capture's warm-up); a live Simple view switching between the far view and the
		// near one draws each one's image at every render.
		TEST_CASE("TextureViews: a texture view far from its parent's origin renders its own snapshot as precisely as a near one" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				CaptureSetup setup(gpu);
				const glm::dvec3 offset(99840.0, 0.0, 0.0);
				for (const RenderTextureViewPath path : { RenderTextureViewPath::Simple, RenderTextureViewPath::Full })
				{
					CAPTURE(static_cast<int>(path));
					RenderSnapshot island = MakeIsland(setup.Fixture, MakeCamera(glm::vec3(0.0f, 0.3f, 1.5f), glm::vec3(0.0f, -0.5f, -3.5f), Size, Size, 1));
					if (path == RenderTextureViewPath::Full)
					{
						island.Post.SsaoEnabled = true;
						island.Post.BloomEnabled = true;
						island.Post.AntiAliasing = RenderAntiAliasing::Taa;
						island.Post.ExposureMode = RenderExposureMode::Auto;
					}
					// The far view's own snapshot as extraction makes it (the island from the view's camera, without UI or texture
					// views), its static cell moved by `offset` (absolute), seen from `offset`.
					RenderSnapshot own = island;
					own.Camera = MakeTextureView(Size, Size, path, 1).Camera;
					own.Ui = {};
					own.TextureViews.clear();
					Ref<RenderStaticSet> moved = CreateRef<RenderStaticSet>(*own.StaticSet);
					for (Ref<const RenderStaticCell>& cell : moved->Cells)
					{
						Ref<RenderStaticCell> copy = CreateRef<RenderStaticCell>(*cell);
						for (MeshDrawItem& item : copy->Items)
							item.World[3] += glm::vec4(glm::vec3(offset), 0.0f);
						copy->Key = glm::ivec2(ComputeStaticCell(glm::dvec3(glm::vec3(copy->Items.front().World[3]))).x, copy->Key.y);
						cell = copy;
					}
					own.StaticSet = moved;
					own.Origin = offset;
					own.AnchorOrigin = glm::dvec3(0.0);
					REQUIRE(glm::dvec3(glm::vec3(own.StaticSet->Cells.front()->Items.front().World[3])).x > 99000.0);
					// The marker: a bright quad facing the view's camera 1.5 m before it, in render space (the own snapshot's only).
					const MeshDrawItem marker = MakeQuad(glm::inverse(own.Camera.View) * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -1.5f))
							* glm::scale(glm::mat4(1.0f), glm::vec3(0.25f)),
						BrightMaterial, 14, false);
					own.Meshes.push_back(marker);
					RenderSnapshot nearView = island;
					nearView.TextureViews.push_back(MakeTextureView(Size, Size, path, 1));
					nearView.Ui.Items.push_back(MakeRawImage(glm::vec2(0.0f), glm::vec2(static_cast<float>(Size)), 0));
					RenderSnapshot nearMarked = nearView;
					nearMarked.Meshes.push_back(marker);
					RenderSnapshot shown = nearView;
					shown.TextureViews.front().Snapshot = CreateRef<RenderSnapshot>(own);
					const Image nearImage = setup.Shoot(nearView);
					const Image markedImage = setup.Shoot(nearMarked);
					REQUIRE(markedImage.Pixels != nearImage.Pixels);
					const Image shownImage = setup.Shoot(shown);
					const std::string difference = DescribeDifference(shownImage.Pixels, markedImage.Pixels, Size);
					CHECK_MESSAGE(difference == "equal", difference);
					CHECK(shownImage.Pixels != nearImage.Pixels);
					CHECK(setup.Shoot(island).Pixels != nearImage.Pixels);

					// Live: the far view, the near one and the far one again, continuing the view's history (the slot's own one
					// restarted at each switch): the far renders draw the marker, the near ones do not.
					if (path != RenderTextureViewPath::Simple)
						continue;
					RenderViewHistory history;
					for (uint64_t frame = 0; frame < 6; ++frame)
					{
						CAPTURE(frame);
						const bool far = frame / 2 != 1;
						RenderSnapshot live = far ? shown : nearView;
						history.Apply(live, 1.0f / 60.0f);
						live.FrameIndex = 600 + frame;
						const std::string liveDifference = DescribeDifference(setup.Fixture.Render(live).Pixels, far ? markedImage.Pixels : nearImage.Pixels, Size);
						CHECK_MESSAGE(liveDifference == "equal", liveDifference);
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}
	}

}
