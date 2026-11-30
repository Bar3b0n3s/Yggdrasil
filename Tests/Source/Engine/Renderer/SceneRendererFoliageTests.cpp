#include "TestsPCH.h"

#include "Engine/Renderer/RenderFoliage.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Graphics/Readback.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/MeshLod.h"
#include "Engine/Renderer/PlanarReflections.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/ProbeCapture.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/DeviceLossTest.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

// The scatter through the renderer's static path (M49, Docs/Decisions/0068-m49-scatter.md decision 3F; SceneRendererStatic.cpp,
// Renderer/RenderFoliage.h). Most cases render a snapshot twice: with a Foliage item, its instances in an in-memory .foliage,
// and as its static twin, the same instances as static items of child entities of the Foliage's (world times their
// TransformSystem local matrix) in a static set built as the scene's RenderStaticCache builds one. The twins draw the same
// pixels. The fixture's 96 x 64 view looks down -Z from the origin.

namespace Engine {

	namespace {

		constexpr uint32_t Width = 96;
		constexpr uint32_t Height = 64;
		constexpr AssetHandle InstancesHandle{ 0x4f11000000000001ull };
		constexpr AssetHandle RedMaterialHandle{ 0x4f11000000000002ull };
		constexpr AssetHandle GreenMaterialHandle{ 0x4f11000000000003ull };
		constexpr AssetHandle FloorMaterialHandle{ 0x4f11000000000004ull };
		constexpr AssetHandle WindMaterialHandle{ 0x4f11000000000005ull };
		constexpr AssetHandle DistantMeshHandle{ 0x4f11000000000006ull };
		constexpr AssetHandle MirrorMaterialHandle{ 0x4f11000000000007ull };
		constexpr AssetHandle LodQuadHandle{ 0x4f11000000000008ull };
		constexpr float LodSwitchSize = 0.1f;
		constexpr AssetHandle QuadMeshHandle{ 8910 }; // the fixture's 2 x 2 quad facing +Z
		constexpr uint64_t FoliageEntity = 500;

		AssetRef<Asset> MakeMaterial(const glm::vec4& baseColor, bool windy = false, const glm::vec3& emissive = glm::vec3(0.0f))
		{
			MaterialData material;
			material.BaseColor = baseColor;
			material.Roughness = 0.6f;
			material.Emissive = emissive;
			material.DoubleSided = true;
			material.Wind = MaterialWind{ .Enabled = windy, .Bend = 0.3f, .Branch = 0.1f, .Flutter = 0.02f, .Stiffness = 0.3f };
			return CreateRef<MaterialData>(std::move(material));
		}

		FoliageInstance MakeInstance(const glm::vec3& position, double turn, float scale)
		{
			const double half = turn * 3.141592653589793;
			FoliageInstance instance;
			instance.Position = position;
			instance.Rotation = EncodeFoliageRotation(glm::dquat(std::cos(half), 0.0, std::sin(half), 0.0));
			instance.Scale = scale;
			return instance;
		}

		// Layer 0: cubes in a row along -Z (one past its fade band, one inside it); layer 1: spheres; layer 2: windy quads; a
		// cube far left in another cell the view culls. All but the far cube lie in the local cell (0, -1): 4 cells.
		FoliageData MakeInstances()
		{
			FoliageData foliage;
			foliage.Layers.resize(3);
			for (int index = 0; index < 6; ++index)
				foliage.Layers[0].push_back(MakeInstance(glm::vec3(6.0f + 0.9f * static_cast<float>(index), 0.4f, -4.0f - 2.0f * static_cast<float>(index)), 0.07 * index, 0.5f));
			foliage.Layers[0].push_back(MakeInstance(glm::vec3(-62.0f, 0.0f, -8.0f), 0.0, 1.0f));
			for (int index = 0; index < 4; ++index)
				foliage.Layers[1].push_back(MakeInstance(glm::vec3(9.5f - 1.1f * static_cast<float>(index), 0.0f, -6.5f - 1.5f * static_cast<float>(index)), 0.0, 0.6f + 0.1f * static_cast<float>(index)));
			for (int index = 0; index < 5; ++index)
				foliage.Layers[2].push_back(MakeInstance(glm::vec3(5.0f + 1.4f * static_cast<float>(index), 0.3f, -9.0f), 0.11 * index, 0.4f));
			CanonicalizeFoliageData(foliage);
			return foliage;
		}

		// The Foliage's world matrix: moved (its local x 8 to the view's centre) and turned slightly, so the instances' world
		// matrices are products.
		glm::mat4 GetFoliageWorld()
		{
			return glm::translate(glm::mat4(1.0f), glm::vec3(-7.8f, -1.2f, 0.3f)) * glm::rotate(glm::mat4(1.0f), 0.01f, glm::vec3(0.0f, 1.0f, 0.0f));
		}

		FoliageItem MakeFoliageItem()
		{
			FoliageItem item{ .Entity = UUID(FoliageEntity), .Instances = InstancesHandle, .World = GetFoliageWorld(), .Layers = {} };
			item.Layers.push_back(FoliageLayerItem{ .Mesh = BuiltinAssetHandles::CubeMesh, .Materials = { RedMaterialHandle }, .CastShadows = true, .ReceiveShadows = true, .Distance = MeshDrawDistance{ .CullDistance = 13.5f, .LodBias = 1.0f, .ShadowLodOffset = 1, .FadeWidth = 0.2f } });
			item.Layers.push_back(FoliageLayerItem{ .Mesh = BuiltinAssetHandles::SphereMesh, .Materials = { GreenMaterialHandle }, .CastShadows = true, .ReceiveShadows = true, .Distance = {} });
			item.Layers.push_back(FoliageLayerItem{ .Mesh = QuadMeshHandle, .Materials = { WindMaterialHandle }, .CastShadows = false, .ReceiveShadows = false, .Distance = {} });
			return item;
		}

		void PublishAssets(Test::SceneRendererIntegrationFixture& fixture, const FoliageData& instances)
		{
			Test::InMemoryAssetManager& assets = fixture.Assets();
			assets.Publish(RedMaterialHandle, MakeMaterial(glm::vec4(0.9f, 0.2f, 0.1f, 1.0f)));
			assets.Publish(GreenMaterialHandle, MakeMaterial(glm::vec4(0.1f, 0.8f, 0.2f, 1.0f)));
			assets.Publish(FloorMaterialHandle, MakeMaterial(glm::vec4(0.6f, 0.6f, 0.6f, 1.0f)));
			assets.Publish(WindMaterialHandle, MakeMaterial(glm::vec4(0.3f, 0.7f, 0.3f, 1.0f), true));
			assets.Publish(MirrorMaterialHandle, CreateRef<MaterialData>([]()
			{
				MaterialData mirror;
				mirror.Metallic = 1.0f;
				mirror.Roughness = 0.0f;
				return mirror;
			}()));
			assets.Publish(InstancesHandle, CreateRef<FoliageData>(instances));
		}

		// The static items of `item`'s instances in `instances` as child entities of the Foliage's would draw: World times the
		// TransformSystem local matrix of a Transform holding the instance's position, decoded rotation and scale.
		std::vector<MeshDrawItem> MakeTwinItems(const FoliageItem& item, const FoliageData& instances)
		{
			std::vector<MeshDrawItem> items;
			for (size_t layer = 0; layer < instances.Layers.size() && layer < item.Layers.size(); ++layer)
			{
				for (const FoliageInstance& instance : instances.Layers[layer])
				{
					const glm::dquat rotation = DecodeFoliageRotation(instance.Rotation);
					TransformComponent transform;
					transform.Translation = instance.Position;
					transform.Rotation = glm::quat(static_cast<float>(rotation.w), static_cast<float>(rotation.x), static_cast<float>(rotation.y), static_cast<float>(rotation.z));
					transform.Scale = glm::vec3(instance.Scale);
					const FoliageLayerItem& look = item.Layers[layer];
					items.push_back(MeshDrawItem{ .World = item.World * TransformSystem::ComputeLocalMatrix(transform),
						.Mesh = look.Mesh,
						.Materials = look.Materials,
						.CastShadows = look.CastShadows,
						.ReceiveShadows = look.ReceiveShadows,
						.Entity = item.Entity,
						.Distance = look.Distance });
				}
			}
			return items;
		}

		// `items` as a static set, each in the cell of its world origin, cells in key order.
		Ref<const RenderStaticSet> MakeStaticSet(std::span<const MeshDrawItem> items)
		{
			std::map<std::pair<int32_t, int32_t>, Ref<RenderStaticCell>> cells;
			uint64_t version = 0;
			for (const MeshDrawItem& item : items)
			{
				const auto key = [](float coordinate)
				{
					return static_cast<int32_t>(std::floor(static_cast<double>(coordinate) / static_cast<double>(StaticCellSize)));
				};
				const std::pair<int32_t, int32_t> cellKey(key(item.World[3].x), key(item.World[3].z));
				Ref<RenderStaticCell>& cell = cells[cellKey];
				if (cell == nullptr)
				{
					cell = CreateRef<RenderStaticCell>();
					cell->Key = glm::ivec2(cellKey.first, cellKey.second);
					cell->Version = ++version;
				}
				cell->Items.push_back(item);
				cell->PickTable.push_back(item.Entity);
			}
			Ref<RenderStaticSet> set = CreateRef<RenderStaticSet>();
			for (const auto& entry : cells)
				set->Cells.push_back(entry.second);
			set->Version = ++version;
			return set;
		}

		LightData MakeSun(uint32_t cascades)
		{
			LightData sun;
			sun.Direction = glm::normalize(glm::vec3(0.3f, -1.0f, -0.4f));
			sun.Intensity = 3.0f;
			sun.CastShadows = true;
			sun.ShadowDistance = 20.0f;
			sun.CascadeCount = cascades;
			sun.Entity = UUID(200);
			return sun;
		}

		// A floor (a dynamic item), a shadowed sun and `wind`, without the scatter.
		RenderSnapshot MakeBase(Test::SceneRendererIntegrationFixture& fixture, const RenderWind& wind)
		{
			RenderSnapshot snapshot = fixture.Snapshot();
			snapshot.Meshes.clear();
			snapshot.PickTable.clear();
			snapshot.Camera.ClearColor = glm::vec3(0.05f, 0.07f, 0.1f);
			snapshot.Environment = RenderEnvironment{ .Environment = {}, .Intensity = 1.0f, .ShowSkybox = false, .FallbackColor = glm::vec3(0.08f) };
			snapshot.Meshes.push_back(MeshDrawItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.4f, -8.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(24.0f, 0.2f, 24.0f)),
				.Mesh = BuiltinAssetHandles::CubeMesh,
				.Materials = { FloorMaterialHandle },
				.CastShadows = false,
				.Entity = UUID(1),
				.PickId = 1 });
			snapshot.PickTable = { UUID(1) };
			snapshot.Lights = { MakeSun(2) };
			snapshot.Wind = wind;
			return snapshot;
		}

		RenderSnapshot WithFoliage(RenderSnapshot snapshot)
		{
			snapshot.Foliage.push_back(MakeFoliageItem());
			return snapshot;
		}

		RenderSnapshot WithTwin(RenderSnapshot snapshot, const FoliageData& instances)
		{
			const std::vector<MeshDrawItem> items = MakeTwinItems(MakeFoliageItem(), instances);
			snapshot.StaticSet = MakeStaticSet(items);
			return snapshot;
		}

		// The fixture's quad with one further level, a single triangle, taking over below LodSwitchSize.
		Ref<MeshData> MakeLodQuad()
		{
			auto mesh = CreateRef<MeshData>();
			mesh->Vertices = {
				{ .Position = { -1, -1, 0 }, .Normal = { 0, 0, 1 }, .Tangent = { 1, 0, 0, 1 }, .TexCoord = { 0, 1 } },
				{ .Position = { 1, -1, 0 }, .Normal = { 0, 0, 1 }, .Tangent = { 1, 0, 0, 1 }, .TexCoord = { 1, 1 } },
				{ .Position = { 1, 1, 0 }, .Normal = { 0, 0, 1 }, .Tangent = { 1, 0, 0, 1 }, .TexCoord = { 1, 0 } },
				{ .Position = { -1, 1, 0 }, .Normal = { 0, 0, 1 }, .Tangent = { 1, 0, 0, 1 }, .TexCoord = { 0, 0 } },
			};
			mesh->Indices = { 0, 1, 2, 0, 2, 3 };
			mesh->Bounds = { { -1, -1, 0 }, { 1, 1, 0 } };
			mesh->Submeshes = { { .IndexCount = 6, .Bounds = mesh->Bounds } };
			mesh->Slots = { {} };
			mesh->LodIndices = { 0, 1, 2 };
			mesh->Lods = { { .ScreenSize = LodSwitchSize, .Submeshes = { { .IndexOffset = 0, .IndexCount = 3 } } } };
			const Status valid = ValidateMeshData(*mesh);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			return mesh;
		}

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

		Image RenderImage(GraphicsDevice& device, Test::SceneRendererIntegrationFixture& fixture, RenderSnapshot snapshot)
		{
			const Status rendered = RenderStatus(device, fixture, snapshot);
			REQUIRE_MESSAGE(rendered.has_value(), rendered.error().ToString());
			return fixture.Read();
		}

		size_t CountDifferences(const Image& a, const Image& b)
		{
			REQUIRE(a.Pixels.size() == b.Pixels.size());
			size_t count = 0;
			for (size_t index = 0; index < a.Pixels.size(); index += 4)
			{
				if (std::memcmp(a.Pixels.data() + index, b.Pixels.data() + index, 4) != 0)
					++count;
			}
			return count;
		}

		uint32_t GetPassDraws(const RenderStats& stats, std::string_view name)
		{
			const RenderPassStats* pass = Test::SceneRendererIntegrationFixture::FindPass(stats, name);
			return pass != nullptr ? pass->DrawCalls : 0;
		}

		const RenderWind Calm{};
		const RenderWind Gale{ .Enabled = true, .Direction = glm::vec3(1.0f, 0.0f, 0.2f), .Strength = 20.0f, .GustStrength = 6.0f, .GustFrequency = 0.3f, .Turbulence = 0.4f, .Time = 12.25 };

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("Foliage: a scatter renders the same bytes as its instances placed as static entities" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				// The W49.2 review (finding 2): a fourth layer of quads with a further level, its instances along the view at level 0,
				// inside the cross-fade band and at level 1, as SelectViewMeshLod finds them from the fixture's camera.
				FoliageData instances = MakeInstances();
				FoliageItem item = MakeFoliageItem();
				item.Layers.push_back(FoliageLayerItem{ .Mesh = LodQuadHandle, .Materials = { GreenMaterialHandle }, .CastShadows = true, .ReceiveShadows = true, .Distance = MeshDrawDistance{ .CullDistance = 0.0f, .LodBias = 1.0f, .ShadowLodOffset = 1, .FadeWidth = 0.2f } });
				const Ref<MeshData> lodQuad = MakeLodQuad();
				instances.Layers.resize(4);
				{
					const CameraData camera = MakeBase(fixture, Calm).Camera;
					const std::array<float, 1> switches = { LodSwitchSize };
					bool fine = false;
					bool fading = false;
					bool coarse = false;
					for (int step = 0; step < 112; ++step)
					{
						const FoliageInstance candidate = MakeInstance(glm::vec3(8.0f, 0.5f, -3.0f - 0.25f * static_cast<float>(step)), 0.0, 0.4f);
						const MeshLodSelection selection =
							SelectViewMeshLod(switches, lodQuad->Bounds, GetFoliageWorld() * GetFoliageInstanceMatrix(candidate), item.Layers[3].Distance, camera);
						bool& found = selection.CrossFade ? fading : (selection.Level == 0 ? fine : coarse);
						if (!found && selection.DrawCount > 0)
						{
							instances.Layers[3].push_back(candidate);
							found = true;
						}
					}
					REQUIRE(fine);
					REQUIRE(fading);
					REQUIRE(coarse);
				}
				CanonicalizeFoliageData(instances);
				PublishAssets(fixture, instances);
				fixture.Assets().Publish(LodQuadHandle, lodQuad);
				for (const RenderWind& wind : { Calm, Gale })
				{
					CAPTURE(wind.Enabled);
					const RenderSnapshot base = MakeBase(fixture, wind);
					RenderSnapshot twinSnapshot = base;
					twinSnapshot.StaticSet = MakeStaticSet(MakeTwinItems(item, instances));
					const Image twin = RenderImage(device, fixture, twinSnapshot);
					const RenderStats twinStats = fixture.Renderer().GetRenderStats();
					RenderSnapshot scatterSnapshot = base;
					scatterSnapshot.Foliage.push_back(item);
					const Image scatter = RenderImage(device, fixture, scatterSnapshot);
					const RenderStats stats = fixture.Renderer().GetRenderStats();
					CHECK(CountDifferences(scatter, twin) == 0);
					CHECK(CountDifferences(scatter, RenderImage(device, fixture, base)) > 0);
					// The scatter counts in its own counters, never the static set's; the levels' and the culls' counters as the
					// twin's. The quads' cell is the cubes' (0, -1).
					CHECK(stats.FoliageInstances == 19);
					CHECK(stats.FoliageCells == 5);
					CHECK(stats.FoliageCellsVisible == 4);
					CHECK(stats.FoliageInstancesVisible == twinStats.VisibleMeshes - 1);
					CHECK(stats.StaticItems == 0);
					CHECK(stats.StaticCells == 0);
					CHECK(twinStats.StaticItems == 19);
					CHECK(stats.DistanceCulledMeshes == twinStats.DistanceCulledMeshes);
					CHECK(stats.DistanceCulledMeshes >= 1);
					CHECK(stats.CulledSubmeshes == twinStats.CulledSubmeshes);
					CHECK(stats.MeshLodDraws == twinStats.MeshLodDraws);
					CHECK(stats.MeshLodDraws[1] > 0);
					CHECK(stats.LodCrossFades == twinStats.LodCrossFades);
					CHECK(stats.LodCrossFades >= 1);
					CHECK(GetPassDraws(stats, "ForwardOpaque") == GetPassDraws(twinStats, "ForwardOpaque"));
					CHECK(GetPassDraws(stats, "DirectionalShadows") == GetPassDraws(twinStats, "DirectionalShadows"));
				}
			}
			device.RunGarbageCollection();
		}

		TEST_CASE("Foliage: a view culls whole foliage cells and fades instances out before their CullDistance" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				// One cube at the middle of each of 64 cells (8 x 8 of 32 m), the view seeing the first only.
				FoliageData grid;
				grid.Layers.resize(1);
				for (int z = 0; z < 8; ++z)
				{
					for (int x = 0; x < 8; ++x)
						grid.Layers[0].push_back(MakeInstance(glm::vec3(16.0f + 32.0f * static_cast<float>(x), 0.0f, -16.0f - 32.0f * static_cast<float>(z)), 0.0, 1.0f));
				}
				CanonicalizeFoliageData(grid);
				PublishAssets(fixture, grid);
				RenderSnapshot snapshot = MakeBase(fixture, Calm);
				FoliageItem item{ .Entity = UUID(FoliageEntity), .Instances = InstancesHandle, .World = glm::translate(glm::mat4(1.0f), glm::vec3(-16.0f, -0.5f, 8.0f)), .Layers = {} };
				item.Layers.push_back(FoliageLayerItem{ .Mesh = BuiltinAssetHandles::CubeMesh, .Materials = { RedMaterialHandle }, .CastShadows = false, .ReceiveShadows = true, .Distance = {} });
				snapshot.Foliage.push_back(item);
				static_cast<void>(RenderImage(device, fixture, snapshot));
				const RenderStats seen = fixture.Renderer().GetRenderStats();
				CHECK(seen.FoliageInstances == 64);
				CHECK(seen.FoliageCells == 64);
				CHECK(seen.FoliageCellsVisible < 64);
				CHECK(seen.FoliageCellsVisible >= 1);
				CHECK(seen.FoliageInstancesVisible == seen.FoliageCellsVisible);
				CHECK(seen.StaticCellsVisible == 0);

				// A CullDistance of 10 m: the cube 8 m away (the nearest cell's, at (0, -0.5, -8)) draws; at 20 m it is culled by
				// distance, the cell with it.
				snapshot.Foliage[0].Layers[0].Distance = MeshDrawDistance{ .CullDistance = 10.0f, .LodBias = 1.0f, .ShadowLodOffset = 1, .FadeWidth = 0.4f };
				const Image near = RenderImage(device, fixture, snapshot);
				CHECK(fixture.Renderer().GetRenderStats().FoliageInstancesVisible == 1);
				snapshot.Foliage[0].World = glm::translate(glm::mat4(1.0f), glm::vec3(-16.0f, -0.5f, -4.0f));
				static_cast<void>(RenderImage(device, fixture, snapshot));
				const RenderStats culled = fixture.Renderer().GetRenderStats();
				CHECK(culled.FoliageInstancesVisible == 0);
				CHECK(culled.DistanceCulledMeshes >= 1);
				// Inside the fade band (from 6 m to 10 m) the cube fades: at 9 m fewer of its pixels than unfaded at 8 m.
				snapshot.Foliage[0].World = glm::translate(glm::mat4(1.0f), glm::vec3(-16.0f, -0.5f, 7.0f));
				const Image fading = RenderImage(device, fixture, snapshot);
				CHECK(fixture.Renderer().GetRenderStats().FoliageInstancesVisible == 1);
				RenderSnapshot unfaded = snapshot;
				unfaded.Foliage[0].Layers[0].Distance = MeshDrawDistance{};
				CHECK(CountDifferences(fading, RenderImage(device, fixture, unfaded)) > 0);
				CHECK(CountDifferences(near, fading) > 0);
			}
			device.RunGarbageCollection();
		}

		TEST_CASE("Foliage: each shadow face draws one draw per key of its visible foliage casters" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				// Thirty cubes of one material in front of the camera: one key, so each cascade face draws them in one draw.
				FoliageData cubes;
				cubes.Layers.resize(1);
				for (int index = 0; index < 30; ++index)
					cubes.Layers[0].push_back(MakeInstance(glm::vec3(-3.0f + 0.2f * static_cast<float>(index), 0.0f, -4.0f - 0.25f * static_cast<float>(index)), 0.0, 0.3f));
				CanonicalizeFoliageData(cubes);
				PublishAssets(fixture, cubes);
				RenderSnapshot snapshot = MakeBase(fixture, Calm);
				FoliageItem item{ .Entity = UUID(FoliageEntity), .Instances = InstancesHandle, .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.9f, 0.0f)), .Layers = {} };
				item.Layers.push_back(FoliageLayerItem{ .Mesh = BuiltinAssetHandles::CubeMesh, .Materials = { RedMaterialHandle }, .CastShadows = true, .ReceiveShadows = true, .Distance = {} });
				snapshot.Foliage.push_back(item);
				static_cast<void>(RenderImage(device, fixture, snapshot));
				const RenderStats stats = fixture.Renderer().GetRenderStats();
				CHECK(stats.FoliageInstancesVisible == 30);
				CHECK(GetPassDraws(stats, "DirectionalShadows") <= 2); // one draw per cascade face
				CHECK(GetPassDraws(stats, "DirectionalShadows") >= 1);
				// Without shadows the layer casts nothing.
				snapshot.Foliage[0].Layers[0].CastShadows = false;
				static_cast<void>(RenderImage(device, fixture, snapshot));
				CHECK(GetPassDraws(fixture.Renderer().GetRenderStats(), "DirectionalShadows") == 0);
			}
			device.RunGarbageCollection();
		}

		TEST_CASE("Foliage: mirror views, captures and picking draw the scatter, and the selection outlines none of it" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				const FoliageData instances = MakeInstances();
				PublishAssets(fixture, instances);
				const RenderSnapshot base = MakeBase(fixture, Calm);
				const RenderSnapshot scatter = WithFoliage(base);
				const RenderSnapshot twin = WithTwin(base, instances);

				// A mirror behind the camera's markers: the scatter's reflection as the twin's.
				RenderSnapshot mirror = scatter;
				const glm::mat4 glass = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.5f, -14.0f)) * glm::scale(glm::mat4(1.0f), glm::vec3(4.0f));
				mirror.Meshes.push_back(MeshDrawItem{ .World = glass, .Mesh = QuadMeshHandle, .Materials = { MirrorMaterialHandle }, .CastShadows = false, .Entity = UUID(900), .PickId = 2 });
				mirror.PickTable.push_back(UUID(900));
				mirror.PlanarReflections.push_back(PlanarReflectionItem{ .World = glass, .Normal = glm::vec3(0.0f, 0.0f, 1.0f), .Entity = UUID(900) });
				RenderSnapshot mirrorTwin = twin;
				mirrorTwin.Meshes = mirror.Meshes;
				mirrorTwin.PickTable = mirror.PickTable;
				mirrorTwin.PlanarReflections = mirror.PlanarReflections;
				CHECK(CountDifferences(RenderImage(device, fixture, mirror), RenderImage(device, fixture, mirrorTwin)) == 0);
				CHECK(fixture.Renderer().GetRenderStats().PlanarReflections == 1);

				// The captures keep the scatter.
				auto viewport = ViewportCapture::CreateForScenes(device, fixture.Pipelines(), fixture.Cache(), fixture.Assets());
				REQUIRE_MESSAGE(viewport.has_value(), viewport.error().ToString());
				const Result<Image> capturedScatter = (*viewport)->Capture({ .Width = 48, .Height = 32 }, scatter);
				REQUIRE_MESSAGE(capturedScatter.has_value(), capturedScatter.error().ToString());
				const Result<Image> capturedTwin = (*viewport)->Capture({ .Width = 48, .Height = 32 }, twin);
				REQUIRE_MESSAGE(capturedTwin.has_value(), capturedTwin.error().ToString());
				CHECK(CountDifferences(*capturedScatter, *capturedTwin) == 0);
				auto probe = ProbeCapture::Create(device, fixture.Pipelines(), fixture.Cache(), fixture.Assets());
				REQUIRE_MESSAGE(probe.has_value(), probe.error().ToString());
				const Result<ProbeCubeCapture> probeScatter = (*probe)->Capture(scatter, glm::vec3(0.0f, 0.5f, -6.5f), 16);
				REQUIRE_MESSAGE(probeScatter.has_value(), probeScatter.error().ToString());
				const Result<ProbeCubeCapture> probeTwin = (*probe)->Capture(twin, glm::vec3(0.0f, 0.5f, -6.5f), 16);
				REQUIRE_MESSAGE(probeTwin.has_value(), probeTwin.error().ToString());
				const Result<ProbeCubeCapture> probeBase = (*probe)->Capture(base, glm::vec3(0.0f, 0.5f, -6.5f), 16);
				REQUIRE_MESSAGE(probeBase.has_value(), probeBase.error().ToString());
				CHECK(probeScatter->Faces == probeTwin->Faces);
				CHECK_FALSE(probeScatter->Faces == probeBase->Faces);

				// Picking an instance names the Foliage's entity through its static record's id.
				RenderSnapshot picking = scatter;
				picking.Flags = RenderViewFlags::Picking;
				const Status picked = RenderStatus(device, fixture, picking);
				REQUIRE_MESSAGE(picked.has_value(), picked.error().ToString());
				uint32_t hits = 0;
				for (uint32_t y = 4; y < Height; y += 6)
				{
					for (uint32_t x = 4; x < Width; x += 6)
					{
						auto ticket = fixture.Renderer().RequestPick({ .X = x, .Y = y, .FrameIndex = picking.FrameIndex, .SceneRevision = picking.SceneRevision, .ViewGeneration = fixture.Renderer().GetViewGeneration() });
						REQUIRE_MESSAGE(ticket.has_value(), ticket.error().ToString());
						device.WaitForIdle();
						const auto ready = fixture.Renderer().PollPick(*ticket, picking.FrameIndex + 2);
						REQUIRE(ready.has_value());
						REQUIRE(ready->has_value());
						const PickResult& result = **ready;
						if (result.PickId >= StaticPickIdBase)
						{
							CHECK(result.Entity == UUID(FoliageEntity));
							++hits;
						}
					}
				}
				CHECK(hits > 0);

				// Selecting the Foliage's entity outlines no instance: the image is the unselected one's, and the mask draws nothing.
				RenderSnapshot selected = scatter;
				selected.Flags = RenderViewFlags::EditorOverlays | RenderViewFlags::Selection;
				selected.SelectedEntities = { UUID(FoliageEntity) };
				RenderSnapshot unselected = scatter;
				unselected.Flags = RenderViewFlags::EditorOverlays | RenderViewFlags::Selection;
				CHECK(CountDifferences(RenderImage(device, fixture, selected), RenderImage(device, fixture, unselected)) == 0);
				CHECK(GetPassDraws(fixture.Renderer().GetRenderStats(), "SelectionMask") == 0);
			}
			device.RunGarbageCollection();
		}

		TEST_CASE("Foliage: a new version of the instances draws the new instances" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				const FoliageData first = MakeInstances();
				PublishAssets(fixture, first);
				const RenderSnapshot scatter = WithFoliage(MakeBase(fixture, Calm));
				const Image before = RenderImage(device, fixture, scatter);
				CHECK(fixture.Renderer().GetRenderStats().FoliageInstances == 16);
				// The W49.2 review (findings 1 and 4): the same item again keeps its cells, so no cell takes a new range (the fixture
				// collects nothing, so a rebuild would hold the old ranges beside new ones), and a second renderer over the same
				// cache draws the cache's cells, sharing their records.
				const GpuResourceCacheStats used = fixture.Cache().GetStats();
				CHECK(used.StaticCellCount == 4);
				CHECK(used.StaticRecordCount == 16);
				static_cast<void>(RenderImage(device, fixture, scatter));
				CHECK(fixture.Cache().GetStats().StaticCellCount == used.StaticCellCount);
				CHECK(fixture.Cache().GetStats().StaticRecordCount == used.StaticRecordCount);
				{
					Result<Scope<SceneRenderer>> other = SceneRenderer::Create(device, fixture.Pipelines(), fixture.Cache(), fixture.Assets(), { Width, Height });
					REQUIRE_MESSAGE(other.has_value(), other.error().ToString());
					RenderSnapshot again = scatter;
					again.FrameIndex = 1000;
					Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
					REQUIRE(list.has_value());
					(*list)->open();
					const Status rendered = (*other)->Render(**list, again);
					(*list)->close();
					(*other)->OnSubmitted(again.FrameIndex, device.ExecuteCommandList(**list));
					REQUIRE_MESSAGE(rendered.has_value(), rendered.error().ToString());
					CHECK((*other)->GetRenderStats().FoliageInstances == 16);
					CHECK(fixture.Cache().GetStats().StaticRecordCount == used.StaticRecordCount);
				}
				// The W49.2 CPU review (finding 1): a copy of the Foliage on another entity at the same World (a terrain duplicated in
				// place) draws cells of its own, and the same item twice in one snapshot takes its cells once, so across the
				// collections between frames no frame takes new cells or ranges.
				RenderSnapshot doubled = scatter;
				FoliageItem copy = scatter.Foliage.front();
				copy.Entity = UUID(0x5151);
				doubled.Foliage.push_back(copy);
				doubled.Foliage.push_back(scatter.Foliage.front());
				static_cast<void>(RenderImage(device, fixture, doubled));
				CHECK(fixture.Renderer().GetRenderStats().FoliageInstances == 32);
				const GpuResourceCacheStats twice = fixture.Cache().GetStats();
				CHECK(twice.StaticCellCount == 2 * used.StaticCellCount);
				CHECK(twice.StaticRecordCount == 2 * used.StaticRecordCount);
				for (int frame = 0; frame < 3; ++frame)
				{
					fixture.Cache().CollectStale();
					static_cast<void>(RenderImage(device, fixture, doubled));
					CHECK(fixture.Cache().GetStats().StaticCellCount == twice.StaticCellCount);
					CHECK(fixture.Cache().GetStats().StaticRecordCount == twice.StaticRecordCount);
				}
				// A new version with the spheres' layer cleared: the next render draws the remaining instances only, as their twin.
				FoliageData second = first;
				second.Layers[1].clear();
				fixture.Assets().Publish(InstancesHandle, CreateRef<FoliageData>(second));
				const Image after = RenderImage(device, fixture, scatter);
				CHECK(fixture.Renderer().GetRenderStats().FoliageInstances == 12);
				CHECK(fixture.Cache().GetStats().StaticCellCount > used.StaticCellCount);
				CHECK(CountDifferences(after, before) > 0);
				CHECK(CountDifferences(after, RenderImage(device, fixture, WithTwin(MakeBase(fixture, Calm), second))) == 0);
			}
			device.RunGarbageCollection();
		}

		TEST_CASE("Foliage: a scatter renders the same bytes after a device loss" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
			PublishAssets(fixture, MakeInstances());
			RenderSnapshot snapshot = WithFoliage(MakeBase(fixture, Gale));
			GraphicsDevice& device = gpu.GetDevice();
			Test::DeviceLossTest test;
			test.Owners = { "GpuResourceCache", "SceneRendererPipelines", "SceneRenderer" };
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
					if (fixture.Renderer().GetRenderStats().FoliageInstancesVisible == 0)
						return MakeError(ErrorCode::InvalidState, "the scatter was not drawn");
					nvrhi::ITexture* image = fixture.Renderer().GetFinalTexture();
					if (image == nullptr)
						return MakeError(ErrorCode::InvalidState, "the renderer has no final texture");
					Readback readback(device);
					ENGINE_TRY_ASSIGN(Image read, readback.ReadTexture(*image));
					pixels = std::move(read.Pixels);
				}
				return pixels;
			};
			for (uint32_t warmUp = 0; warmUp <= RenderTargetPool::DefaultKeepFrames; ++warmUp)
			{
				const Result<std::vector<std::byte>> steady = test.Use();
				REQUIRE_MESSAGE(steady.has_value(), steady.error().ToString());
			}
			const Result<Test::DeviceLossReport> report = Test::RunDeviceLossTest(gpu, test);
			REQUIRE_MESSAGE(report.has_value(), report.error().ToString());
			CHECK(fixture.Cache().GetStats().FoliageCount == 1);
		}

		TEST_CASE("MeshLods: a mesh's imported CullDistance culls its renderers and its foliage instances beyond it" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				// A unit cube mesh whose draw distance is 10 m (GltfImporter's CullDistance, cooked into MeshData version 4).
				FoliageData one;
				one.Layers.resize(1);
				one.Layers[0].push_back(MakeInstance(glm::vec3(0.0f), 0.0, 1.0f));
				PublishAssets(fixture, one);
				Ref<MeshData> distant = CreateRef<MeshData>();
				for (const glm::vec2 corner : { glm::vec2(-1.0f, -1.0f), glm::vec2(1.0f, -1.0f), glm::vec2(1.0f, 1.0f), glm::vec2(-1.0f, 1.0f) })
				{
					const glm::vec3 position(corner * 0.5f, 0.0f);
					distant->Vertices.push_back({ .Position = position, .Normal = { 0.0f, 0.0f, 1.0f }, .Tangent = { 1.0f, 0.0f, 0.0f, 1.0f }, .TexCoord = (corner + 1.0f) * 0.5f });
					distant->Bounds.Extend(position);
				}
				distant->Indices = { 0, 1, 2, 0, 2, 3 };
				distant->Submeshes.push_back({ .IndexOffset = 0, .IndexCount = 6, .MaterialSlot = 0, .Bounds = distant->Bounds });
				distant->Slots.push_back({ .Name = "Default" });
				distant->CullDistance = 10.0f;
				fixture.Assets().Publish(DistantMeshHandle, distant);
				const auto make = [&fixture](float distance)
				{
					RenderSnapshot snapshot = MakeBase(fixture, Calm);
					snapshot.Lights.clear();
					snapshot.Meshes.push_back(MeshDrawItem{ .World = glm::translate(glm::mat4(1.0f), glm::vec3(-0.6f, 0.0f, -distance)), .Mesh = DistantMeshHandle, .Materials = { RedMaterialHandle }, .Entity = UUID(2), .PickId = 2 });
					snapshot.PickTable.push_back(UUID(2));
					FoliageItem item{ .Entity = UUID(FoliageEntity), .Instances = InstancesHandle, .World = glm::translate(glm::mat4(1.0f), glm::vec3(0.6f, 0.0f, -distance)), .Layers = {} };
					item.Layers.push_back(FoliageLayerItem{ .Mesh = DistantMeshHandle, .Materials = { GreenMaterialHandle }, .CastShadows = false, .ReceiveShadows = true, .Distance = MeshDrawDistance{ .CullDistance = 0.0f, .LodBias = 1.0f, .ShadowLodOffset = 1, .FadeWidth = 0.0f } });
					snapshot.Foliage.push_back(item);
					snapshot.Meshes[1].Distance.FadeWidth = 0.0f;
					return snapshot;
				};
				// Within 10 m both draw; beyond it neither, each counted as culled by distance.
				static_cast<void>(RenderImage(device, fixture, make(6.0f)));
				const RenderStats near = fixture.Renderer().GetRenderStats();
				CHECK(near.FoliageInstancesVisible == 1);
				CHECK(near.DistanceCulledMeshes == 0);
				const Image far = RenderImage(device, fixture, make(14.0f));
				const RenderStats beyond = fixture.Renderer().GetRenderStats();
				CHECK(beyond.FoliageInstancesVisible == 0);
				CHECK(beyond.DistanceCulledMeshes == 2);
				// Beyond it the image is the base's; a layer's or a renderer's own CullDistance above 0 outdraws the mesh's.
				RenderSnapshot base = MakeBase(fixture, Calm);
				base.Lights.clear();
				CHECK(CountDifferences(far, RenderImage(device, fixture, base)) == 0);
				RenderSnapshot outdrawn = make(14.0f);
				outdrawn.Meshes[1].Distance.CullDistance = 50.0f;
				outdrawn.Foliage[0].Layers[0].Distance.CullDistance = 50.0f;
				static_cast<void>(RenderImage(device, fixture, outdrawn));
				const RenderStats own = fixture.Renderer().GetRenderStats();
				CHECK(own.FoliageInstancesVisible == 1);
				CHECK(own.DistanceCulledMeshes == 0);

				// The W49.2 review (finding 3): the dynamic casters and the selection mask resolve the distance too. Under the sun
				// the renderer casts within 10 m and not beyond (the floor and the foliage layer cast nothing); selected, it is
				// outlined within 10 m and not beyond.
				const auto lit = [&make](float distance)
				{
					RenderSnapshot snapshot = make(distance);
					snapshot.Lights = { MakeSun(2) };
					return snapshot;
				};
				static_cast<void>(RenderImage(device, fixture, MakeBase(fixture, Calm)));
				const uint32_t baseCasters = GetPassDraws(fixture.Renderer().GetRenderStats(), "DirectionalShadows");
				static_cast<void>(RenderImage(device, fixture, lit(14.0f)));
				CHECK(GetPassDraws(fixture.Renderer().GetRenderStats(), "DirectionalShadows") == baseCasters);
				static_cast<void>(RenderImage(device, fixture, lit(6.0f)));
				CHECK(GetPassDraws(fixture.Renderer().GetRenderStats(), "DirectionalShadows") > baseCasters);
				const auto selected = [&make](float distance)
				{
					RenderSnapshot snapshot = make(distance);
					snapshot.Flags = RenderViewFlags::EditorOverlays | RenderViewFlags::Selection;
					snapshot.SelectedEntities = { UUID(2) };
					return snapshot;
				};
				static_cast<void>(RenderImage(device, fixture, selected(14.0f)));
				CHECK(GetPassDraws(fixture.Renderer().GetRenderStats(), "SelectionMask") == 0);
				static_cast<void>(RenderImage(device, fixture, selected(6.0f)));
				CHECK(GetPassDraws(fixture.Renderer().GetRenderStats(), "SelectionMask") == 1);
			}
			device.RunGarbageCollection();
		}

		// M52's merge over M49 (the LayerMask rule, ADR 0060 decision 2;
		// Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 7): a foliage instance takes its
		// Foliage's render layer, which its cells and their items carry, so the layer filter of the static path leaves
		// a whole Foliage out of a camera whose layers miss it, in the view and in its shadow faces, as if the scatter
		// were absent; a camera of both layers draws it as before. The mask is part of the cells' key
		// (GpuResourceCache::GetFoliageCells): the same Foliage on another layer is built again, never drawn from cells
		// of the first.
		TEST_CASE("Foliage: a camera whose layers exclude a Foliage's render layer draws none of its instances" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				Test::SceneRendererIntegrationFixture fixture(gpu, Width, Height);
				constexpr uint32_t MinimapLayer = 1u << 1;
				const FoliageData instances = MakeInstances();
				PublishAssets(fixture, instances);
				const RenderSnapshot base = MakeBase(fixture, Calm);
				const Image bare = RenderImage(device, fixture, base);
				const uint32_t bareShadowDraws = GetPassDraws(fixture.Renderer().GetRenderStats(), "DirectionalShadows");
				// On Default, the item's own layer by default: every camera draws it.
				RenderSnapshot onDefault = WithFoliage(base);
				onDefault.Camera.LayerMask = DefaultRenderLayerMask;
				const Image drawn = RenderImage(device, fixture, onDefault);
				const RenderStats drawnStats = fixture.Renderer().GetRenderStats();
				REQUIRE(drawnStats.FoliageInstancesVisible > 0);
				REQUIRE(GetPassDraws(drawnStats, "DirectionalShadows") > bareShadowDraws);
				REQUIRE(CountDifferences(drawn, bare) > 0);

				// The same Foliage on the Minimap layer: a camera of Default alone draws neither its instances nor
				// their shadows.
				RenderSnapshot onMinimap = WithFoliage(base);
				onMinimap.Foliage[0].LayerMask = MinimapLayer;
				onMinimap.Camera.LayerMask = DefaultRenderLayerMask;
				const Image excluded = RenderImage(device, fixture, onMinimap);
				const RenderStats excludedStats = fixture.Renderer().GetRenderStats();
				CHECK(excludedStats.FoliageInstances == drawnStats.FoliageInstances);
				CHECK(excludedStats.FoliageCells == drawnStats.FoliageCells);
				CHECK(excludedStats.FoliageCellsVisible == 0);
				CHECK(excludedStats.FoliageInstancesVisible == 0);
				CHECK(GetPassDraws(excludedStats, "DirectionalShadows") == bareShadowDraws);
				CHECK(CountDifferences(excluded, bare) == 0);

				// A camera of both layers draws it as on Default.
				onMinimap.Camera.LayerMask = DefaultRenderLayerMask | MinimapLayer;
				CHECK(CountDifferences(RenderImage(device, fixture, onMinimap), drawn) == 0);
				CHECK(fixture.Renderer().GetRenderStats().FoliageInstancesVisible == drawnStats.FoliageInstancesVisible);
			}
			device.RunGarbageCollection();
		}
	}

}
