#include "TestsPCH.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/PointShadowMaps.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/SpotShadowAtlas.h"
#include "Support/DeviceLossTest.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The renderer core in render space (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3E and 3F): cell-anchored
// static and foliage records rebased on the GPU by Common/RenderSpace.slang, static culling against boxes rebased per view, and
// the static shadow cache keyed on absolute data, so an origin move reuses its maps (as the W68.3 review's measure decided). Most cases render a scene at home (origin 0) and its far twins: the same
// scene translated by a multiple of RenderOriginGrid and rendered at an origin moved by it, its anchor kept at home's
// (AnchorOrigin 0), so every render-space value, every record's rebased translation (the scene's coordinates lie on a 1/16 m
// grid, exact at 100 km) and every world-anchored pattern is home's. The fixture's 96 x 64 view looks down -Z.

namespace Engine {

	namespace {

		constexpr uint32_t Width = 96;
		constexpr uint32_t Height = 64;
		constexpr AssetHandle GreyMaterial{ 0x6868000000000001ull };
		constexpr AssetHandle RedMaterial{ 0x6868000000000002ull };
		constexpr AssetHandle GreenMaterial{ 0x6868000000000003ull };
		constexpr AssetHandle InstancesHandle{ 0x6868000000000004ull };
		constexpr AssetHandle HeightfieldHandle{ 0x6868000000000005ull };
		constexpr uint64_t FoliageEntity = 60;
		constexpr uint64_t OddEntity = 70;

		// The far places, multiples of RenderOriginGrid nearest the brief's (7,900, 7,900) and (15,000, 15,000), the map's corner
		// and 100 km (decision 3M's offsets).
		constexpr std::array<glm::dvec3, 4> FarPlaces{ glm::dvec3(7936.0, 0.0, 7936.0), glm::dvec3(15104.0, 0.0, 15104.0), glm::dvec3(24576.0, 0.0, 24576.0),
			glm::dvec3(99840.0, 0.0, 0.0) };

		void PublishAssets(Test::SceneRendererIntegrationFixture& fixture)
		{
			Test::InMemoryAssetManager& assets = fixture.Assets();
			const auto material = [](const glm::vec4& color)
			{
				MaterialData data;
				data.BaseColor = color;
				data.Roughness = 0.6f;
				data.DoubleSided = true;
				return CreateRef<MaterialData>(std::move(data));
			};
			assets.Publish(GreyMaterial, material(glm::vec4(0.6f, 0.6f, 0.6f, 1.0f)));
			assets.Publish(RedMaterial, material(glm::vec4(0.9f, 0.2f, 0.1f, 1.0f)));
			assets.Publish(GreenMaterial, material(glm::vec4(0.1f, 0.8f, 0.2f, 1.0f)));
			FoliageData foliage;
			foliage.Layers.resize(1);
			for (int index = 0; index < 5; ++index)
			{
				FoliageInstance instance;
				instance.Position = glm::vec3(0.875f * static_cast<float>(index), 0.25f, -4.0f - 1.5f * static_cast<float>(index));
				instance.Rotation = EncodeFoliageRotation(glm::dquat(1.0, 0.0, 0.0, 0.0));
				instance.Scale = 0.375f;
				foliage.Layers[0].push_back(instance);
			}
			CanonicalizeFoliageData(foliage);
			assets.Publish(InstancesHandle, CreateRef<FoliageData>(std::move(foliage)));
			assets.Publish(HeightfieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(33)));
		}

		glm::mat4 Place(const glm::vec3& position, const glm::vec3& scale = glm::vec3(1.0f), float turn = 0.0f)
		{
			return glm::translate(glm::mat4(1.0f), position) * glm::rotate(glm::mat4(1.0f), glm::radians(turn), glm::vec3(0.0f, 1.0f, 0.0f))
				* glm::scale(glm::mat4(1.0f), scale);
		}

		MeshDrawItem MakeItem(const glm::mat4& world, AssetHandle mesh, AssetHandle material, uint64_t entity, bool castShadows = true)
		{
			return MeshDrawItem{ .World = world, .Mesh = mesh, .Materials = { material }, .CastShadows = castShadows, .Entity = UUID(entity) };
		}

		// One static item: its matrix at home and its precise translation there (its float translation unless given).
		struct StaticPlacement
		{
			MeshDrawItem Item{};
			glm::dvec3 Translation{ 0.0 };
		};

		StaticPlacement MakeStatic(const glm::mat4& world, AssetHandle mesh, AssetHandle material, uint64_t entity, bool castShadows = true)
		{
			return StaticPlacement{ .Item = MakeItem(world, mesh, material, entity, castShadows), .Translation = glm::dvec3(glm::vec3(world[3])) };
		}

		// `placements` moved by `offset` as a static set, as RenderStaticCache builds one: each item in the cell of its precise
		// translation, its World's translation that translation rounded once, the cell's Translations the precise ones, cells in
		// key order, items in their order.
		Ref<const RenderStaticSet> MakeStaticSet(std::span<const StaticPlacement> placements, const glm::dvec3& offset)
		{
			std::map<std::pair<int32_t, int32_t>, Ref<RenderStaticCell>> cells;
			uint64_t version = 0;
			for (const StaticPlacement& placement : placements)
			{
				const glm::dvec3 translation = placement.Translation + offset;
				const glm::ivec3 key = ComputeStaticCell(translation);
				Ref<RenderStaticCell>& cell = cells[{ key.x, key.z }];
				if (cell == nullptr)
				{
					cell = CreateRef<RenderStaticCell>();
					cell->Key = glm::ivec2(key.x, key.z);
					cell->Version = ++version;
				}
				MeshDrawItem item = placement.Item;
				item.World[3] = glm::vec4(glm::vec3(translation), 1.0f);
				cell->Items.push_back(item);
				cell->PickTable.push_back(item.Entity);
				cell->Translations.push_back(translation);
			}
			Ref<RenderStaticSet> set = CreateRef<RenderStaticSet>();
			for (const auto& entry : cells)
				set->Cells.push_back(entry.second);
			set->Version = ++version;
			return set;
		}

		// The scenery's static items at home: a floor, cubes of two materials, a sphere, a mirrored cube and a cube in a farther
		// cell; with `odd`, a selected cube whose precise translation lies off the float grid of its record's offset.
		std::vector<StaticPlacement> MakeStatics(bool odd)
		{
			std::vector<StaticPlacement> statics{
				MakeStatic(Place(glm::vec3(0.0f, -1.625f, -8.0f), glm::vec3(24.0f, 0.25f, 24.0f)), BuiltinAssetHandles::CubeMesh, GreyMaterial, 1, false),
				MakeStatic(Place(glm::vec3(-2.25f, -0.875f, -6.0f), glm::vec3(1.0f), 20.0f), BuiltinAssetHandles::CubeMesh, RedMaterial, 2),
				MakeStatic(Place(glm::vec3(2.375f, -0.875f, -9.0f), glm::vec3(1.0f), 50.0f), BuiltinAssetHandles::CubeMesh, GreenMaterial, 3),
				MakeStatic(Place(glm::vec3(-1.0f, -0.5f, -10.0f), glm::vec3(1.375f)), BuiltinAssetHandles::SphereMesh, GreenMaterial, 4),
				MakeStatic(Place(glm::vec3(1.625f, 0.375f, -5.0f), glm::vec3(-0.75f, 0.75f, 0.75f), 15.0f), BuiltinAssetHandles::CubeMesh, RedMaterial, 5),
				MakeStatic(Place(glm::vec3(-0.5f, -0.5f, -40.125f), glm::vec3(2.0f)), BuiltinAssetHandles::CubeMesh, RedMaterial, 6),
			};
			if (odd)
			{
				// In front of the camera, its cell other than the origin's at every far place, so each record's rebase rounds.
				const glm::dvec3 translation(-1.0 / 3.0, 0.125 + 1.0 / 9.0, -5.0 - 1.0 / 7.0);
				// It casts no shadow, so its silhouette is all it changes in the image.
				StaticPlacement placement = MakeStatic(Place(glm::vec3(translation), glm::vec3(1.25f), 25.0f), BuiltinAssetHandles::CubeMesh, GreenMaterial, OddEntity, false);
				placement.Translation = translation;
				statics.push_back(placement);
			}
			return statics;
		}

		LightData MakeLight(RenderLightType type, const glm::vec3& position, const glm::vec3& direction, float intensity, uint64_t entity)
		{
			LightData light;
			light.Type = type;
			light.Position = position;
			light.Direction = glm::normalize(direction);
			light.Intensity = intensity;
			light.Range = type == RenderLightType::Point ? 6.0f : 12.0f;
			light.CastShadows = true;
			light.ShadowDistance = 20.0f;
			light.CascadeCount = 2;
			light.Entity = UUID(entity);
			return light;
		}

		// The scenery translated by `offset` (a multiple of RenderOriginGrid) and seen at the origin `offset` with the anchor at
		// home: the static items (MakeStatics), a scatter of five cubes, a terrain below the floor, a dynamic cube, a shadowed
		// sun of two cascades, a shadowed spot and a shadowed point light, the camera at the origin looking down -Z.
		RenderSnapshot MakeScenery(Test::SceneRendererIntegrationFixture& fixture, const glm::dvec3& offset, bool odd = false)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Camera.FarClip = 60.0f;
			snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, snapshot.Camera.VerticalFov, snapshot.Camera.OrthographicSize,
				snapshot.Camera.NearClip, snapshot.Camera.FarClip, Width, Height);
			snapshot.Camera.ClearColor = glm::vec3(0.05f, 0.07f, 0.1f);
			snapshot.Camera.Entity = UUID(80);
			snapshot.Environment = RenderEnvironment{ .Environment = {}, .Intensity = 1.0f, .ShowSkybox = false, .FallbackColor = glm::vec3(0.08f) };
			snapshot.Quality.ShadowMapSize = 512;
			snapshot.Meshes = { MakeItem(Place(glm::vec3(0.75f, 0.5f, -4.25f), glm::vec3(0.5f), 30.0f), BuiltinAssetHandles::CubeMesh, RedMaterial, 50) };
			snapshot.PickTable.clear();
			snapshot.Meshes.front().PickId = 1;
			snapshot.PickTable.push_back(snapshot.Meshes.front().Entity);
			snapshot.StaticSet = MakeStaticSet(MakeStatics(odd), offset);
			FoliageItem foliage{ .Entity = UUID(FoliageEntity), .Instances = InstancesHandle, .World = glm::translate(glm::mat4(1.0f), glm::vec3(-3.0f, -1.25f, 0.5f)), .Layers = {} };
			foliage.Layers.push_back(FoliageLayerItem{ .Mesh = BuiltinAssetHandles::CubeMesh, .Materials = { GreenMaterial }, .CastShadows = true, .ReceiveShadows = true, .Distance = {} });
			foliage.Cell = glm::ivec3(offset / static_cast<double>(StaticCellSize));
			snapshot.Foliage.push_back(foliage);
			TerrainItem terrain;
			terrain.World = glm::translate(glm::mat4(1.0f), glm::vec3(-16.0f, -1.75f, -28.0f));
			terrain.Heightfield = HeightfieldHandle;
			terrain.Size = glm::vec2(32.0f);
			terrain.HeightScale = 1.0f;
			terrain.Layers = { TerrainLayerItem{ .Tint = glm::vec3(0.3f, 0.5f, 0.2f), .Tiling = 4.0f, .Roughness = 0.8f } };
			terrain.Entity = UUID(90);
			snapshot.Terrains.push_back(terrain);
			snapshot.Lights = { MakeLight(RenderLightType::Directional, glm::vec3(0.0f), glm::vec3(0.3f, -1.0f, -0.4f), 3.0f, 100),
				MakeLight(RenderLightType::Spot, glm::vec3(0.0f, 3.0f, -6.0f), glm::vec3(0.0f, -1.0f, 0.0f), 40.0f, 101),
				MakeLight(RenderLightType::Point, glm::vec3(-2.0f, 1.25f, -7.0f), glm::vec3(0.0f, -1.0f, 0.0f), 20.0f, 102) };
			snapshot.Origin = offset;
			snapshot.AnchorOrigin = glm::dvec3(0.0);
			return snapshot;
		}

		// `snapshot` (in the render space of its Origin) seen from `origin` instead: the same absolute scene, its render-space
		// camera, dynamic items, terrains and lights moved by Origin - origin (a multiple of RenderOriginGrid, exact), its
		// static set and scatter (cell-anchored, absolute) and its anchor unchanged, its history (when it continues) the
		// previous camera seen from the new origin.
		RenderSnapshot SeenFrom(RenderSnapshot snapshot, const glm::dvec3& origin)
		{
			const glm::vec3 shift(snapshot.Origin - origin);
			snapshot.Camera.Position += shift;
			snapshot.Camera.View = glm::mat4(glm::dmat4(snapshot.Camera.View) * glm::translate(glm::dmat4(1.0), -glm::dvec3(shift)));
			if (snapshot.Camera.PreviousViewProjection.has_value())
				snapshot.Camera.PreviousViewProjection = glm::mat4(glm::dmat4(*snapshot.Camera.PreviousViewProjection) * glm::translate(glm::dmat4(1.0), -glm::dvec3(shift)));
			for (MeshDrawItem& item : snapshot.Meshes)
				item.World[3] += glm::vec4(shift, 0.0f);
			for (TerrainItem& terrain : snapshot.Terrains)
				terrain.World[3] += glm::vec4(shift, 0.0f);
			for (LightData& light : snapshot.Lights)
				light.Position += shift;
			snapshot.Origin = origin;
			return snapshot;
		}

		// `snapshot` with its camera moved by `step` in render space, its view following.
		RenderSnapshot WithCameraMoved(RenderSnapshot snapshot, const glm::vec3& step)
		{
			snapshot.Camera.Position += step;
			snapshot.Camera.View = glm::mat4(glm::dmat4(snapshot.Camera.View) * glm::translate(glm::dmat4(1.0), -glm::dvec3(step)));
			return snapshot;
		}

		// `snapshot` as a continuing view's frame (its history its own camera) or a restarted one's.
		RenderSnapshot WithHistory(RenderSnapshot snapshot, bool continues)
		{
			snapshot.Camera.PreviousViewProjection = continues ? std::optional<glm::mat4>(snapshot.Camera.Projection * snapshot.Camera.View) : std::nullopt;
			return snapshot;
		}

		// `snapshot` with its spot and point light replaced by MaxSpotShadowLights shadowed spot lights 3 m up looking down and
		// MaxPointShadowLights shadowed point lights 1 m up, on a 1/16 m grid over the scenery in view, and rain, anchored at the
		// view's origin as extraction anchors it (decision 3F's worst case for the static shadow cache, the W68.3 review's).
		RenderSnapshot WithLampsAndRain(RenderSnapshot snapshot)
		{
			snapshot.Lights.resize(1); // the sun
			for (uint32_t index = 0; index < MaxSpotShadowLights; ++index)
			{
				const glm::vec3 position(-3.0f + 2.0f * static_cast<float>(index % 4), 3.0f, -5.0f - 2.5f * static_cast<float>(index / 4));
				LightData spot = MakeLight(RenderLightType::Spot, position, glm::vec3(0.0f, -1.0f, 0.0f), 30.0f, 200 + index);
				spot.Range = 6.0f;
				snapshot.Lights.push_back(spot);
			}
			for (uint32_t index = 0; index < MaxPointShadowLights; ++index)
			{
				const glm::vec3 position(-2.0f + 2.0f * static_cast<float>(index % 4), 1.0f, -5.75f - 2.5f * static_cast<float>(index / 4));
				LightData point = MakeLight(RenderLightType::Point, position, glm::vec3(0.0f, -1.0f, 0.0f), 8.0f, 300 + index);
				point.Range = 3.0f;
				snapshot.Lights.push_back(point);
			}
			snapshot.Weather = RenderWeather{ .Enabled = true, .Area = 10.0f, .Time = 1.0, .Entity = UUID(400) };
			snapshot.AnchorOrigin = snapshot.Origin;
			return snapshot;
		}

		size_t CountDifferences(const Image& a, const Image& b)
		{
			REQUIRE(a.Pixels.size() == b.Pixels.size());
			size_t count = 0;
			for (size_t index = 0; index + 4 <= a.Pixels.size(); index += 4)
			{
				if (std::memcmp(a.Pixels.data() + index, b.Pixels.data() + index, 4) != 0)
					++count;
			}
			return count;
		}

		// Renders `snapshot` at the next frame index and reads the image back.
		Image RenderNext(Test::SceneRendererIntegrationFixture& fixture, RenderSnapshot snapshot, uint64_t& frame)
		{
			snapshot.FrameIndex = ++frame;
			return fixture.Render(snapshot);
		}

	}

	TEST_SUITE("Renderer")
	{
		// Decision 3E's records (rule 3): every static and foliage record holds its cell and an offset written once from the
		// precise translation, and the one rebase adds (cell - the view's origin cell) * 32 on the GPU. The scenery's far twins
		// at the four places draw home's image byte for byte, through the same cells, culls, levels and shadows.
		TEST_CASE("SceneRenderer: cell-anchored static and foliage records draw far from the origin as at home" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				PublishAssets(fixture);
				uint64_t frame = 100;
				const Image home = RenderNext(fixture, MakeScenery(fixture, glm::dvec3(0.0)), frame);
				const RenderStats homeStats = fixture.Renderer().GetRenderStats();
				REQUIRE(homeStats.StaticCellsVisible > 0);
				REQUIRE(homeStats.FoliageInstancesVisible > 0);
				REQUIRE(homeStats.ShadowedSpotLights == 1);
				REQUIRE(homeStats.ShadowedPointLights == 1);
				for (const glm::dvec3& place : FarPlaces)
				{
					CAPTURE(place.x);
					CAPTURE(place.z);
					const Image image = RenderNext(fixture, MakeScenery(fixture, place), frame);
					CHECK(CountDifferences(image, home) == 0);
					const RenderStats stats = fixture.Renderer().GetRenderStats();
					CHECK(stats.VisibleMeshes == homeStats.VisibleMeshes);
					CHECK(stats.StaticCellsVisible == homeStats.StaticCellsVisible);
					CHECK(stats.FoliageCellsVisible == homeStats.FoliageCellsVisible);
					CHECK(stats.FoliageInstancesVisible == homeStats.FoliageInstancesVisible);
					CHECK(stats.CulledSubmeshes == homeStats.CulledSubmeshes);
					CHECK(stats.DistanceCulledMeshes == homeStats.DistanceCulledMeshes);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3E's one rebase (ApplyRenderSpace) serves the prepass, the forward pass and the selection mask alike, so a
		// selected static item whose record's rebase rounds (its precise translation off the float grid, its cell other than the
		// origin's) is outlined as at home: no outline inside its silhouette (the mask's depth test meets the prepass's depth
		// bits at every pixel it covers), and its silhouette drawn whole.
		TEST_CASE("SceneRenderer: the prepass, the forward pass and the selection mask place a far static item at the same depth bits" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				PublishAssets(fixture);
				uint64_t frame = 200;
				std::optional<size_t> homeSilhouette;
				std::array<glm::dvec3, FarPlaces.size() + 1> places{};
				std::copy(FarPlaces.begin(), FarPlaces.end(), places.begin() + 1);
				for (const glm::dvec3& place : places)
				{
					CAPTURE(place.x);
					CAPTURE(place.z);
					const RenderSnapshot without = MakeScenery(fixture, place);
					const RenderSnapshot plain = MakeScenery(fixture, place, true);
					RenderSnapshot selected = plain;
					selected.Flags = RenderViewFlags::EditorOverlays | RenderViewFlags::Selection;
					selected.SelectedEntities = { UUID(OddEntity) };
					const Image withoutImage = RenderNext(fixture, without, frame);
					const Image plainImage = RenderNext(fixture, plain, frame);
					const Image selectedImage = RenderNext(fixture, selected, frame);
					size_t silhouette = 0;
					size_t outline = 0;
					size_t outlineInside = 0;
					for (size_t index = 0; index + 4 <= plainImage.Pixels.size(); index += 4)
					{
						const bool inside = std::memcmp(plainImage.Pixels.data() + index, withoutImage.Pixels.data() + index, 4) != 0;
						const bool outlined = std::memcmp(selectedImage.Pixels.data() + index, plainImage.Pixels.data() + index, 4) != 0;
						silhouette += inside ? 1 : 0;
						outline += outlined ? 1 : 0;
						outlineInside += inside && outlined ? 1 : 0;
					}
					CHECK(silhouette > 60);
					CHECK(outline > 20);
					CHECK(outlineInside == 0);
					// Drawn whole: as at home, within a pixel or two its far translation's rounding may move.
					if (!homeSilhouette.has_value())
						homeSilhouette = silhouette;
					CHECK(silhouette + 2 >= *homeSilhouette);
					CHECK(silhouette <= *homeSilhouette + 2);
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3E's culling (decision 4.12, rebased per view): a static cell whose box straddles the frustum's left edge 100 km
		// out is tested against its box rebased by the view's origin, exactly, so it is drawn as at home.
		TEST_CASE("SceneRenderer: a static cell straddling the frustum's edge at 100 km is drawn" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				PublishAssets(fixture);
				uint64_t frame = 300;
				// The left edge at z = -8 lies at x = -8 tan(40.89 degrees), about -6.93 m: the cube spans -7.375 to -6.375.
				const std::array<StaticPlacement, 1> straddling{ MakeStatic(Place(glm::vec3(-6.875f, -0.5f, -8.0f)), BuiltinAssetHandles::CubeMesh, RedMaterial, 7) };
				const auto make = [&fixture, &straddling](const glm::dvec3& offset, bool withCube)
				{
					RenderSnapshot snapshot = MakeScenery(fixture, offset);
					snapshot.Foliage.clear();
					snapshot.Terrains.clear();
					snapshot.Meshes.clear();
					snapshot.PickTable.clear();
					snapshot.StaticSet = MakeStaticSet(withCube ? std::span<const StaticPlacement>(straddling) : std::span<const StaticPlacement>(), offset);
					return snapshot;
				};
				const glm::dvec3 farPlace = FarPlaces.back();
				const Image empty = RenderNext(fixture, make(farPlace, false), frame);
				const Image home = RenderNext(fixture, make(glm::dvec3(0.0), true), frame);
				CHECK(fixture.Renderer().GetRenderStats().StaticCellsVisible == 1);
				const Image image = RenderNext(fixture, make(farPlace, true), frame);
				const RenderStats stats = fixture.Renderer().GetRenderStats();
				CHECK(stats.StaticCells == 1);
				CHECK(stats.StaticCellsVisible == 1);
				CHECK(stats.VisibleMeshes == 1);
				CHECK(CountDifferences(image, empty) > 0);
				CHECK(CountDifferences(image, home) == 0);
				// Drawn at the view's left edge only.
				for (uint32_t y = 0; y < Height; ++y)
				{
					for (uint32_t x = Width / 2; x < Width; ++x)
					{
						CAPTURE(x);
						CAPTURE(y);
						REQUIRE(Test::SceneRendererIntegrationFixture::Channel(image, x, y) == Test::SceneRendererIntegrationFixture::Channel(empty, x, y));
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3E (rule 3): the static and foliage records are origin-independent, so a view whose origin moves a grid step
		// (the same absolute scene and camera seen from the next origin) writes no static record and keeps the scatter's built
		// cells, at every far place.
		TEST_CASE("GpuResourceCache: an origin move rebuilds no foliage cell and rewrites no static record" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				PublishAssets(fixture);
				uint64_t frame = 400;
				for (const glm::dvec3& place : FarPlaces)
				{
					CAPTURE(place.x);
					CAPTURE(place.z);
					const RenderSnapshot before = WithHistory(MakeScenery(fixture, place), false);
					static_cast<void>(RenderNext(fixture, before, frame));
					CHECK(fixture.Renderer().GetRenderStats().StaticRecordsWritten > 0);
					const std::vector<Ref<const RenderStaticCell>>* built = fixture.Cache().GetFoliageCells(before.Foliage.front());
					REQUIRE(built != nullptr);
					REQUIRE_FALSE(built->empty());
					const std::vector<Ref<const RenderStaticCell>> cells = *built;
					for (const glm::dvec3& step : { glm::dvec3(RenderOriginGrid, 0.0, 0.0), glm::dvec3(0.0, -RenderOriginGrid, RenderOriginGrid) })
					{
						const RenderSnapshot moved = SeenFrom(WithHistory(before, true), place + step);
						static_cast<void>(RenderNext(fixture, moved, frame));
						const RenderStats stats = fixture.Renderer().GetRenderStats();
						CHECK(stats.StaticRecordsWritten == 0);
						CHECK(stats.FoliageInstancesVisible > 0);
						CHECK(*fixture.Cache().GetFoliageCells(moved.Foliage.front()) == cells);
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3F, as the W68.3 review's measure decided (rule 6): every cached map is keyed on absolute data (each face's
		// light's world position, the casters' world matrices, the precipitation face's world place), so a view whose origin
		// moves reuses them all: 16 shadowed point lights and 16 shadowed spot lights (the budgets, decision 3F's worst case)
		// and rain, each view anchored at its origin as extraction anchors it. Reused while the origin stays, across a move and
		// back, and across a camera step that reorders the spot lights, each image byte-identical to a render whose maps are
		// drawn afresh.
		TEST_CASE("ShadowPass: an origin move reuses every cached shadow map and draws the same shadows" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				PublishAssets(fixture);
				uint64_t frame = 500;
				const glm::dvec3 place = FarPlaces[1];
				const RenderSnapshot atPlace = WithLampsAndRain(MakeScenery(fixture, place));
				RenderSnapshot moved = SeenFrom(atPlace, place + glm::dvec3(RenderOriginGrid, 0.0, 0.0));
				moved.AnchorOrigin = moved.Origin;
				const auto expectCached = [&fixture](bool cached)
				{
					const RenderStats stats = fixture.Renderer().GetRenderStats();
					CHECK(stats.ShadowedSpotLights == MaxSpotShadowLights);
					CHECK(stats.ShadowedPointLights == MaxPointShadowLights);
					CHECK(stats.CachedSpotShadows == (cached ? MaxSpotShadowLights : 0u));
					CHECK(stats.CachedPointShadows == (cached ? MaxPointShadowLights : 0u));
					const auto row = std::ranges::find(stats.Passes, std::string_view("PrecipitationOcclusion"), &RenderPassStats::Name);
					REQUIRE(row != stats.Passes.end());
					CHECK((row->DrawCalls == 0) == cached);
				};
				const Image fresh = RenderNext(fixture, WithHistory(atPlace, false), frame);
				expectCached(false);
				CHECK(RenderNext(fixture, WithHistory(atPlace, true), frame).Pixels == fresh.Pixels);
				expectCached(true);
				const Image movedFresh = RenderNext(fixture, WithHistory(moved, false), frame);
				expectCached(false);
				// Back at the first origin, then across the move with a continuing history: every map reused, and again after it.
				static_cast<void>(RenderNext(fixture, WithHistory(atPlace, false), frame));
				static_cast<void>(RenderNext(fixture, WithHistory(atPlace, true), frame));
				expectCached(true);
				for (int again = 0; again < 2; ++again)
				{
					CAPTURE(again);
					CHECK(RenderNext(fixture, WithHistory(moved, true), frame).Pixels == movedFresh.Pixels);
					expectCached(true);
				}
				// And back across it: the maps drawn at the first origin still serve.
				CHECK(RenderNext(fixture, WithHistory(atPlace, true), frame).Pixels == fresh.Pixels);
				expectCached(true);
				// A camera step that reorders the spot lights' importance among the same slots (two pairs of them tie at the
				// camera's x, and a sixteenth of a metre east parts them the other way) keeps the atlas: its tiles are hashed in
				// slot order.
				const RenderSnapshot stepped = WithCameraMoved(moved, glm::vec3(0.0625f, 0.0f, 0.0f));
				const Image steppedFresh = RenderNext(fixture, WithHistory(stepped, false), frame);
				expectCached(false);
				static_cast<void>(RenderNext(fixture, WithHistory(moved, false), frame));
				static_cast<void>(RenderNext(fixture, WithHistory(moved, true), frame));
				expectCached(true);
				CHECK(RenderNext(fixture, WithHistory(stepped, true), frame).Pixels == steppedFresh.Pixels);
				expectCached(true);
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3F's measure of the move frame, as the W68.3 review's measure decided: the frame that moves the origin draws the
		// shadow work of a frame that keeps it (the cascades', and no static layer: the spot atlas, the point maps and their
		// terrain faces are reused), less than a frame with the cache cleared (a restarted history), and the next frame the same.
		TEST_CASE("ShadowPass: an origin move's frame draws the shadow work of a frame that keeps its origin" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				PublishAssets(fixture);
				uint64_t frame = 600;
				for (const glm::dvec3& place : FarPlaces)
				{
					CAPTURE(place.x);
					CAPTURE(place.z);
					const RenderSnapshot atPlace = MakeScenery(fixture, place);
					const RenderSnapshot moved = SeenFrom(atPlace, place + glm::dvec3(0.0, 0.0, -RenderOriginGrid));
					static_cast<void>(RenderNext(fixture, WithHistory(moved, false), frame));
					const RenderStats cleared = fixture.Renderer().GetRenderStats();
					REQUIRE(cleared.ShadowDraws > 0);
					REQUIRE(cleared.TerrainShadowChunks > 0);
					static_cast<void>(RenderNext(fixture, WithHistory(atPlace, false), frame));
					static_cast<void>(RenderNext(fixture, WithHistory(atPlace, true), frame));
					const RenderStats steady = fixture.Renderer().GetRenderStats();
					CHECK(steady.CachedSpotShadows == 1);
					CHECK(steady.CachedPointShadows == 1);
					CHECK(steady.ShadowDraws < cleared.ShadowDraws);
					CHECK(steady.TerrainShadowChunks < cleared.TerrainShadowChunks);
					for (int again = 0; again < 2; ++again)
					{
						CAPTURE(again);
						static_cast<void>(RenderNext(fixture, WithHistory(moved, true), frame));
						const RenderStats move = fixture.Renderer().GetRenderStats();
						CHECK(move.CachedSpotShadows == 1);
						CHECK(move.CachedPointShadows == 1);
						CHECK(move.ShadowDraws == steady.ShadowDraws);
						CHECK(move.TerrainShadowChunks == steady.TerrainShadowChunks);
					}
				}
			}
			gpu.GetDevice().RunGarbageCollection();
		}

		// Decision 3E's cost: the 224-byte records are the renderer's as before (no new GPU object kind), so a renderer drawing
		// the scenery 100 km out recovers from a device loss with the same image, which is home's.
		TEST_CASE("SceneRenderer: a renderer drawing far from the origin recovers from a device loss with the same image" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
			PublishAssets(fixture);
			GraphicsDevice& device = gpu.GetDevice();
			uint64_t frame = 700;
			const Image home = RenderNext(fixture, MakeScenery(fixture, glm::dvec3(0.0)), frame);
			RenderSnapshot snapshot = MakeScenery(fixture, FarPlaces.back());
			Test::DeviceLossTest test;
			test.Owners = { "GpuResourceCache", "SceneRendererPipelines", "SceneRenderer" };
			test.Use = [&device, &fixture, &snapshot, &frame]() -> Result<std::vector<std::byte>>
			{
				std::vector<std::byte> pixels;
				for (uint32_t slot = 0; slot < device.GetFramesInFlight(); ++slot)
				{
					snapshot.FrameIndex = ++frame;
					ENGINE_TRY_ASSIGN(nvrhi::CommandListHandle list, device.CreateCommandList());
					list->open();
					const Status rendered = fixture.Renderer().Render(*list, snapshot);
					list->close();
					fixture.Renderer().OnSubmitted(snapshot.FrameIndex, device.ExecuteCommandList(*list));
					ENGINE_TRY(rendered);
					if (fixture.Renderer().GetRenderStats().StaticCellsVisible == 0)
						return MakeError(ErrorCode::InvalidState, "the static items were not drawn");
					nvrhi::ITexture* image = fixture.Renderer().GetFinalTexture();
					if (image == nullptr)
						return MakeError(ErrorCode::InvalidState, "the renderer has no final texture");
					Readback readback(device);
					ENGINE_TRY_ASSIGN(Image read, readback.ReadTexture(*image));
					pixels = std::move(read.Pixels);
				}
				return pixels;
			};
			// The view's targets reach their steady state in the pool first, as the other renderer loss cases do.
			for (uint32_t warmUp = 0; warmUp <= RenderTargetPool::DefaultKeepFrames; ++warmUp)
			{
				const Result<std::vector<std::byte>> steady = test.Use();
				REQUIRE_MESSAGE(steady.has_value(), steady.error().ToString());
				CHECK(*steady == home.Pixels);
			}
			const Result<Test::DeviceLossReport> report = Test::RunDeviceLossTest(gpu, test);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
		}
	}

}
