#include "TestsPCH.h"
#include "Engine/Renderer/GpuResourceCache.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/BuiltinMeshes.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Graphics/GpuResourceTracker.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PlaySession.h"
#include "Shared/MaterialConstants.h"
#include "Support/ExpectLog.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"
#include "Support/TestOptions.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// M65 (Docs/Decisions/0087-m65-island-streaming.md decisions 3F and 3G): the GPU prefetch of an island's meshes, textures and
// materials over the frames before its activation, under a byte budget a frame, and the release of the mirrors of the assets an
// island's unload released. The names are the Roadmap's M65 acceptance, verbatim.

namespace Engine {

	namespace {

		constexpr AssetHandle KelpIsland{ 0x65c0e0001 };
		constexpr AssetHandle KelpMesh{ 0x65c0e0002 };
		constexpr AssetHandle KelpMaterial{ 0x65c0e0003 };
		constexpr AssetHandle KelpTexture{ 0x65c0e0004 };

		// A `size` x `size` RGBA8 texture of one level, every byte `value`.
		Ref<TextureData> MakeTexture(uint32_t size, uint8_t value)
		{
			Ref<TextureData> texture = CreateRef<TextureData>();
			texture->Format = TextureFormat::RGBA8Unorm;
			texture->Width = size;
			texture->Height = size;
			texture->Mips.push_back({ .Width = size, .Height = size, .Offset = 0, .Size = static_cast<uint64_t>(size) * size * 4 });
			texture->Pixels.assign(static_cast<size_t>(size) * size * 4, std::byte{ value });
			return texture;
		}

		// The live GPU objects of `device` by type, after its garbage collection.
		std::array<uint64_t, GpuResourceTypeCount> CountLive(GraphicsDevice& device)
		{
			device.WaitForIdle();
			device.RunGarbageCollection();
			std::array<uint64_t, GpuResourceTypeCount> counts{};
			for (size_t type = 0; type < GpuResourceTypeCount; ++type)
				counts[type] = device.GetResourceTracker().GetLiveCount(static_cast<GpuResourceType>(type));
			return counts;
		}

		// A world whose anchor "Kelp" places an island drawing the kelp mesh with the kelp material, whose base colour is the kelp
		// texture: the three registered but Unloaded (published, then released), as an exported game's are before their island.
		struct KelpWorld
		{
			Test::ScriptTestFixture Fixture{ { .Mode = RunModes::Editor, .TestMode = true } };

			explicit KelpWorld(uint32_t activationDelayTicks)
			{
				Test::InMemoryAssetManager& assets = Fixture.GetAssetManager();
				const Ref<MaterialData> material = CreateRef<MaterialData>();
				material->BaseColorMap.SetHandle(KelpTexture);
				assets.Publish(KelpTexture, MakeTexture(64, 90), "Assets/Textures/Kelp.png");
				assets.Publish(KelpMaterial, material, "Assets/Materials/Kelp.material");
				// A cube, as the placeholder's: no shared default stream grows for it, so the live counts are the island's alone.
				assets.Publish(KelpMesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)), "Assets/Models/Kelp.mesh");
				UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0x65c0e);
				const Scope<Scene> island = Scene::Create({ .Name = "Island", .Seed = 0, .Registry = &Fixture.GetTypes(), .IdGenerator = &ids, .Runtime = false });
				MeshRendererComponent renderer;
				renderer.Mesh.SetHandle(KelpMesh);
				renderer.Materials.emplace_back().SetHandle(KelpMaterial);
				island->CreateEntity("Kelp").AddComponent<MeshRendererComponent>(renderer);
				Result<Json> document = SceneSerializer::ToJson(*island);
				REQUIRE_MESSAGE(document.has_value(), (document ? "" : document.error().ToString()));
				const Ref<SceneData> data = CreateRef<SceneData>();
				data->Document = CreateRef<const Json>(std::move(*document));
				assets.Publish(KelpIsland, data, "Assets/Scenes/Kelp.scene");
				for (const AssetHandle handle : { KelpMesh, KelpMaterial, KelpTexture })
					REQUIRE(assets.Release(handle).has_value());
				SubSceneComponent subScene{ .ActivationDelayTicks = activationDelayTicks };
				subScene.Scene.SetHandle(KelpIsland);
				Fixture.GetScene().CreateEntity("Kelp").AddComponent<SubSceneComponent>(subScene);
			}

			[[nodiscard]] Scope<PlaySession> Start()
			{
				PlaySessionSpecification specification{};
				specification.Registry = &Fixture.GetTypes();
				specification.Assets = &Fixture.GetAssetManager();
				specification.Seed = 31;
				specification.ScriptSchemas = Fixture.GetSchemaSnapshot();
				specification.TestMode = true;
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, Fixture.GetScene());
				REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
				(*started)->SetExtractionEnabled(false);
				return std::move(*started);
			}

			// SubScene:Load or :Unload of the anchor, between ticks.
			static void Request(PlaySession& session, bool load)
			{
				const Result<ScriptEvaluation> evaluated = session.GetScripts()->Evaluate(std::format("Scene.FindByPath(\"/Kelp\").SubScene:{}()", load ? "Load" : "Unload"), {});
				REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
			}

			[[nodiscard]] static SubSceneState GetState(PlaySession& session)
			{
				return session.GetScene().FindEntityByPath("/Kelp").GetComponent<SubSceneComponent>().State;
			}

			// The draw of the placed kelp: its MeshRenderer's mirrors, as a render's Prepare stage takes them.
			static void Draw(PlaySession& session, GpuResourceCache& cache)
			{
				const Entity kelp = session.GetScene().FindEntityByPath("/Kelp/Kelp");
				REQUIRE(kelp.IsValid());
				const MeshRendererComponent& renderer = kelp.GetComponent<MeshRendererComponent>();
				CHECK_FALSE(cache.GetMesh(renderer.Mesh.GetHandle()).IsPlaceholder);
				for (const auto& material : renderer.Materials)
					CHECK_FALSE(cache.GetMaterial(material.GetHandle()).IsPlaceholder);
			}
		};

	}

	TEST_SUITE("Renderer")
	{
		// Decision 3F: queued textures of 16 KiB each upload while a frame's bytes stay within its budget, at least one a frame
		// whatever its size; a draw of a queued asset uploads it at once and counts a late upload, which its queued item then
		// passes by; a material uploads with its textures; a released asset's item is dropped, and so is a material whose
		// texture was released; an item still Loading keeps its place ahead of the rest; a device loss empties the queue with
		// the mirrors; and an upload the device has no memory for, after the trim and retry, inserts no mirror, warns once,
		// leaves its item to its first draw and ends the call (the W65.3 review's finding 3).
		TEST_CASE("GpuResourceCache: a prefetch uploads at most its byte budget a frame, at least one mirror, and a device loss empties its queue"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::InMemoryAssetManager assets;
			std::vector<AssetHandle> textures;
			for (uint64_t index = 0; index < 9; ++index)
			{
				textures.push_back(AssetHandle(0x65c1e0010 + index));
				assets.Publish(textures.back(), MakeTexture(64, static_cast<uint8_t>(20 * index)));
			}
			constexpr uint64_t TextureBytes = 64 * 64 * 4;
			constexpr AssetHandle Mesh{ 0x65c1e0001 };
			constexpr AssetHandle Material{ 0x65c1e0002 };
			assets.Publish(Mesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::Cube)));
			const Ref<MaterialData> material = CreateRef<MaterialData>();
			material->BaseColorMap.SetHandle(textures[3]);
			assets.Publish(Material, material);
			{
				Test::HeadlessGpuFixture gpu;
				ENGINE_REQUIRE_GPU(gpu);
				GraphicsDevice& device = gpu.GetDevice();
				{
					GpuResourceCache cache(device, assets);
					// The built-in textures a material's empty slots bind, resident before the counts below.
					static_cast<void>(cache.GetMaterial(AssetHandle()));
					const size_t baseTextures = cache.GetStats().TextureCount;

					// The island's order: three textures, the mesh, the material and its texture; a scene and an unknown handle are
					// no item.
					cache.QueuePrefetch(std::array{ textures[0], textures[1], textures[2], Mesh, Material, textures[3], KelpIsland, AssetHandle(0x65c1e00ff) });
					CHECK(cache.GetStats().PrefetchQueued == 6);
					cache.QueuePrefetch(std::array{ textures[0] }); // queued already
					CHECK(cache.GetStats().PrefetchQueued == 6);

					// 40 KiB: two 16 KiB textures, the third would pass it.
					CHECK(cache.UploadPrefetched(40 * 1024) == 2 * TextureBytes);
					CHECK(cache.GetStats().TextureCount == baseTextures + 2);
					CHECK(cache.GetStats().PrefetchQueued == 4);
					// 1 byte: still one mirror.
					CHECK(cache.UploadPrefetched(1) == TextureBytes);
					CHECK(cache.GetStats().TextureCount == baseTextures + 3);
					CHECK(cache.GetStats().PrefetchQueued == 3);

					// A draw before its turn: uploaded at once, a late upload.
					CHECK(cache.GetStats().LateUploads == 0);
					static_cast<void>(cache.GetTexture(textures[3]));
					CHECK(cache.GetStats().LateUploads == 1);
					CHECK(cache.GetStats().PrefetchQueued == 2);
					// The mesh's bytes and the material's constants (its texture resident), within the default budget.
					const AssetRef<MeshData> cube = AssetCast<MeshData>(assets.Load(Mesh).value_or(nullptr));
					REQUIRE(cube != nullptr);
					const uint64_t meshBytes = std::span(cube->Vertices).size_bytes() + std::span(cube->Indices).size_bytes();
					CHECK(cache.UploadPrefetched() >= meshBytes + sizeof(MaterialConstants));
					CHECK(cache.GetStats().PrefetchQueued == 0);
					CHECK(cache.GetStats().MeshCount >= 1);
					const size_t materials = cache.GetStats().MaterialCount;
					static_cast<void>(cache.GetMaterial(Material));
					CHECK(cache.GetStats().MaterialCount == materials); // resident: the prefetch made it
					CHECK(cache.GetStats().LateUploads == 1);
					CHECK(cache.GetStats().PrefetchUploadedBytes >= 3 * TextureBytes + meshBytes);

					// A released asset's item is dropped.
					cache.QueuePrefetch(std::array{ textures[4] });
					REQUIRE(assets.Release(textures[4]).has_value());
					const size_t before = cache.GetStats().TextureCount;
					CHECK(cache.UploadPrefetched() == 0);
					CHECK(cache.GetStats().TextureCount == before);
					CHECK(cache.GetStats().PrefetchQueued == 0);

					// An item still Loading keeps its place ahead of the rest, which upload past it.
					assets.HoldLoading(textures[5], true);
					cache.QueuePrefetch(std::array{ textures[5], textures[6] });
					CHECK(cache.UploadPrefetched() == TextureBytes);
					CHECK(cache.GetStats().PrefetchQueued == 1);
					CHECK(cache.UploadPrefetched() == 0);
					CHECK(cache.GetStats().PrefetchQueued == 1);
					assets.HoldLoading(textures[5], false);
					CHECK(cache.UploadPrefetched() == TextureBytes);
					CHECK(cache.GetStats().PrefetchQueued == 0);

					// A material whose texture was released is dropped.
					constexpr AssetHandle Released{ 0x65c1e0003 };
					const Ref<MaterialData> stale = CreateRef<MaterialData>();
					stale->BaseColorMap.SetHandle(textures[7]);
					assets.Publish(Released, stale);
					REQUIRE(assets.Release(textures[7]).has_value());
					const size_t materialsBefore = cache.GetStats().MaterialCount;
					cache.QueuePrefetch(std::array{ Released });
					CHECK(cache.UploadPrefetched() == 0);
					CHECK(cache.GetStats().PrefetchQueued == 0);
					CHECK(cache.GetStats().MaterialCount == materialsBefore);

					// A device loss: the queue goes with the mirrors.
					cache.QueuePrefetch(std::array{ textures[8], textures[6] });
					CHECK(cache.GetStats().PrefetchQueued == 2);
					device.GetDiagnostics().SetDeviceLost(true);
					device.ReportDeviceLost("GpuResourceCacheStreamingTests");
					const Status recovered = device.Recover(nullptr);
					REQUIRE_MESSAGE(recovered.has_value(), recovered.error().ToString());
					CHECK(cache.GetStats().PrefetchQueued == 0);
					CHECK(cache.GetStats().TextureCount == 0);
					CHECK(cache.UploadPrefetched() == 0);
				}
				device.RunGarbageCollection();
			}

			// Out of memory: every sampled texture's creation fails (GpuFault::OomTexture), so the queued texture's upload fails
			// after the trim and retry: no mirror, one warning, the call ends there with the mesh still queued, and the texture
			// is left to its first draw; the next call uploads the mesh.
			Test::HeadlessGpuFixture oom({ .InjectFault = GpuFault::OomTexture });
			ENGINE_REQUIRE_GPU(oom);
			{
				GpuResourceCache cache(oom.GetDevice(), assets);
				const size_t baseTextures = cache.GetStats().TextureCount;
				cache.QueuePrefetch(std::array{ textures[0], Mesh });
				{
					Test::ExpectLog warning(LogLevel::Warn, "The streaming prefetch leaves");
					CHECK(cache.UploadPrefetched() == 0);
				}
				CHECK(cache.GetStats().TextureCount == baseTextures);
				CHECK(cache.GetStats().PrefetchQueued == 1);
				CHECK(cache.UploadPrefetched() > 0);
				CHECK(cache.GetStats().PrefetchQueued == 0);
				CHECK(cache.GetStats().MeshCount >= 1);
			}
			oom.GetDevice().RunGarbageCollection();
		}

		// Decision 3G: the kelp island's draw mirrors its mesh, material and texture; its unload releases the three assets at the
		// session's ReleaseStreamedAssets (the host's safe point), and CollectReleased drops their three mirrors (a built-in's and
		// a placeholder's stay), so the device's live objects return to their count before the island; loaded and unloaded
		// again, they return to it again.
		TEST_CASE("GpuResourceCache: the mirrors of released assets go at the next collection, and live counts return to their baseline after an island unloads"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			KelpWorld world(2);
			const Scope<PlaySession> session = world.Start();
			{
				GpuResourceCache cache(device, world.Fixture.GetAssetManager());
				static_cast<void>(cache.GetMaterial(AssetHandle()));
				static_cast<void>(cache.GetMesh(AssetHandle()));
				const GpuResourceCacheStats base = cache.GetStats();
				const std::array<uint64_t, GpuResourceTypeCount> baseline = CountLive(device);
				for (int cycle = 0; cycle < 2; ++cycle)
				{
					CAPTURE(cycle);
					KelpWorld::Request(*session, true);
					Test::RunTicks(*session, 4);
					REQUIRE(KelpWorld::GetState(*session) == SubSceneState::Loaded);
					KelpWorld::Draw(*session, cache);
					CHECK(cache.GetStats().MeshCount == base.MeshCount + 1);
					CHECK(cache.GetStats().TextureCount == base.TextureCount + 1);
					CHECK(cache.GetStats().MaterialCount == base.MaterialCount + 1);
					// Nothing released while the island stands.
					CHECK(session->ReleaseStreamedAssets() == 0);
					CHECK(cache.CollectReleased() == 0);

					KelpWorld::Request(*session, false);
					Test::RunTicks(*session, 2);
					REQUIRE(KelpWorld::GetState(*session) == SubSceneState::Unloaded);
					CHECK(session->ReleaseStreamedAssets() == 3);
					CHECK(cache.CollectReleased() == 3);
					cache.CollectStale();
					CHECK(cache.GetStats().MeshCount == base.MeshCount);
					CHECK(cache.GetStats().TextureCount == base.TextureCount);
					CHECK(cache.GetStats().MaterialCount == base.MaterialCount);
					INFO("live after the unload: ", device.GetResourceTracker().DescribeLiveCounts());
					CHECK(CountLive(device) == baseline);
				}
				CHECK(session->GetReleasedAssetCount() == 6);
			}
			device.RunGarbageCollection();
		}

		// Decision 3F: the kelp island prepared inline at its request hands its loaded assets to the host's prefetch
		// (PlaySession::TakeStreamingPrefetch), which uploads them in the frame after, five ticks before its activation; the
		// first draw of the placed island finds every mirror resident: no upload and no late upload.
		TEST_CASE("GpuResourceCache: an island's prefetched mirrors are resident when its first frame draws them" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			KelpWorld world(6);
			const Scope<PlaySession> session = world.Start();
			{
				GpuResourceCache cache(device, world.Fixture.GetAssetManager());
				static_cast<void>(cache.GetMaterial(AssetHandle()));
				const GpuResourceCacheStats base = cache.GetStats();
				KelpWorld::Request(*session, true);
				Test::RunTicks(*session, 1);
				REQUIRE(KelpWorld::GetState(*session) == SubSceneState::Preparing);
				const std::vector<AssetHandle> prefetch = session->TakeStreamingPrefetch();
				CHECK(prefetch == std::vector<AssetHandle>{ KelpMesh, KelpMaterial, KelpTexture });
				CHECK(session->TakeStreamingPrefetch().empty()); // each taken once
				cache.QueuePrefetch(prefetch);
				CHECK(cache.UploadPrefetched() > 0);
				const GpuResourceCacheStats prefetched = cache.GetStats();
				CHECK(prefetched.PrefetchQueued == 0);
				CHECK(prefetched.MeshCount == base.MeshCount + 1);
				CHECK(prefetched.TextureCount == base.TextureCount + 1);
				CHECK(prefetched.MaterialCount == base.MaterialCount + 1);

				Test::RunTicks(*session, 8);
				REQUIRE(KelpWorld::GetState(*session) == SubSceneState::Loaded);
				KelpWorld::Draw(*session, cache);
				const GpuResourceCacheStats drawn = cache.GetStats();
				CHECK(drawn.MeshCount == prefetched.MeshCount);
				CHECK(drawn.TextureCount == prefetched.TextureCount);
				CHECK(drawn.MaterialCount == prefetched.MaterialCount);
				CHECK(drawn.LateUploads == 0);
				CHECK(drawn.UploadFailures == 0);
			}
			device.RunGarbageCollection();
		}
	}

}
