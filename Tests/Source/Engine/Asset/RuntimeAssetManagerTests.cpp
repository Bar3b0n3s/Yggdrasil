#include "TestsPCH.h"

#include "Engine/Asset/RuntimeAssetManager.h"

#include "Engine/Asset/AssetLoaderRegistry.h"
#include "Engine/Asset/AudioClipData.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/BuiltinMeshes.h"
#include "Engine/Asset/BuiltinTextures.h"
#include "Engine/Asset/CookedFormat.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/AssetPipeline/PakWriter.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Jobs/MainThreadQueue.h"
#include "Engine/Core/RingBufferSink.h"
#include "Support/ExpectLog.h"
#include "Support/SceneTestFixture.h"

#include <array>
#include <vector>

namespace Engine {

	namespace {

		constexpr AssetHandle TrackMesh{ 0x77e1a0c4d2b95f01ull };
		constexpr AssetHandle TrackTexture{ 0x77e1a0c4d2b95f02ull };
		constexpr AssetHandle TestTexture{ 0x0000000000000190ull };
		constexpr AssetHandle PlayerScript{ 0x5a5a5a5a5a5a5a5aull };
		constexpr AssetHandle Music{ 0x5a5a5a5a5a5a5a5bull };
		constexpr AssetHandle BrokenSound{ 0x5a5a5a5a5a5a5a5cull };

		Buffer MakeGamePak(bool corruptMesh)
		{
			PakWriter writer;
			REQUIRE(writer.Add({ .Handle = TrackMesh, .Type = "Mesh", .Path = "Assets/Models/Track.glb#mesh:0:Straight", .Data = CookMesh(GenerateBuiltinMesh(BuiltinMesh::Plane), 1) })
					.has_value());
			Buffer pak = writer.Build();
			if (corruptMesh)
			{
				// Flip a byte in the middle of the only entry's data (it starts right after the 64-byte header).
				pak[64 + 100] ^= std::byte{ 0x10 };
			}
			return pak;
		}

		Ref<const PakReader> OpenPak(Buffer bytes, std::string name)
		{
			Result<Ref<const PakReader>> reader = PakReader::OpenMemory(std::move(bytes), std::move(name));
			REQUIRE_MESSAGE(reader.has_value(), reader.error().ToString());
			return *reader;
		}

		// A pak of the entries `add` adds, opened.
		template<typename Add>
		Ref<const PakReader> MakePak(std::string name, Add&& add)
		{
			PakWriter writer;
			add(writer);
			return OpenPak(writer.Build(), std::move(name));
		}

		// The manager's services for one test.
		struct RuntimeEnvironment
		{
			MainThreadQueue Queue;
			JobSystem Jobs;
			Scope<TypeRegistry> Registry = Test::CreateBuiltinRegistry();
			AssetLoaderRegistry Loaders;

			explicit RuntimeEnvironment(uint32_t workerCount = 0)
				: Jobs(workerCount, Queue)
			{
				RegisterBuiltinLoaders(Loaders);
			}

			[[nodiscard]] RuntimeAssetManagerSpecification GetSpecification()
			{
				return { .Jobs = &Jobs, .MainThread = &Queue, .Registry = Registry.get(), .Loaders = &Loaders };
			}
		};

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("RuntimeAssetManager: serves cooked assets and built-ins from paks")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			Result<Ref<const PakReader>> pak = PakReader::OpenMemory(MakeGamePak(false), "Game.pak");
			REQUIRE(pak.has_value());
			REQUIRE(manager.AddPak(*pak).has_value());

			CHECK(manager.Resolve("Assets/Models/Track.glb#mesh:0:Straight") == TrackMesh);
			CHECK(manager.Resolve(TrackMesh.ToString()) == TrackMesh);
			CHECK(manager.GetAssetType(TrackMesh) == AssetType::Mesh);
			CHECK(manager.GetReferencePath(TrackMesh) == "Assets/Models/Track.glb#mesh:0:Straight");
			CHECK(manager.GetMetadata(TrackMesh) == nullptr);
			Result<AssetRef<Asset>> loaded = manager.Load(TrackMesh);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK(AssetCast<MeshData>(*loaded) != nullptr);
			CHECK(manager.GetState(TrackMesh) == AssetState::Loaded);
			CHECK(manager.GetVersion(TrackMesh) == 1);

			// Procedural built-ins need no pak entry.
			CHECK(manager.Resolve("engine://Meshes/Cube") == BuiltinAssetHandles::CubeMesh);
			CHECK(manager.Load(BuiltinAssetHandles::CubeMesh).has_value());

			// The same pak twice: every handle is already served.
			Result<Ref<const PakReader>> again = PakReader::OpenMemory(MakeGamePak(false), "Again.pak");
			REQUIRE(again.has_value());
			const Status added = manager.AddPak(*again);
			REQUIRE_FALSE(added.has_value());
			CHECK(added.error().GetCode() == ErrorCode::AlreadyExists);
		}

		// Docs/Decisions/0030-m19-contract.md decision 2 (the replay start fingerprint): an asset's cooked hash is the XXH64 of
		// the cooked artifact its pak entry holds, read from the TOC without loading it; a procedural built-in has no artifact
		// and an unknown handle no entry.
		TEST_CASE("RuntimeAssetManager: the cooked hash of an asset is the XXH64 of its pak entry's artifact")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			const Buffer cooked = CookMesh(GenerateBuiltinMesh(BuiltinMesh::Plane), 1);
			REQUIRE(manager.AddPak(MakePak("Game.pak", [&cooked](PakWriter& writer)
			{
				REQUIRE(writer.Add({ .Handle = TrackMesh, .Type = "Mesh", .Path = "Assets/Models/Track.glb#mesh:0:Straight", .Data = cooked }).has_value());
			})).has_value());

			const Result<uint64_t> hash = manager.GetCookedHash(TrackMesh);
			REQUIRE_MESSAGE(hash.has_value(), hash.error().ToString());
			CHECK(*hash == XXH64(cooked));
			CHECK(manager.GetState(TrackMesh) == AssetState::Unloaded);

			const Result<uint64_t> procedural = manager.GetCookedHash(BuiltinAssetHandles::CubeMesh);
			REQUIRE_FALSE(procedural.has_value());
			CHECK(procedural.error().GetCode() == ErrorCode::InvalidArgument);
			const Result<uint64_t> null = manager.GetCookedHash(AssetHandle());
			REQUIRE_FALSE(null.has_value());
			CHECK(null.error().GetCode() == ErrorCode::InvalidArgument);
			const Result<uint64_t> unknown = manager.GetCookedHash(TrackTexture);
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetCode() == ErrorCode::NotFound);
		}

		// ADR 0022 decision 5 (stream A): the Runtime notifies the load observer exactly as the editor does, so gate 9 counts
		// cooked loads by their pak table-of-contents path.
		TEST_CASE("RuntimeAssetManager: the load observer sees each successful load of a registered asset")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			Result<Ref<const PakReader>> pak = PakReader::OpenMemory(MakeGamePak(false), "Game.pak");
			REQUIRE(pak.has_value());
			REQUIRE(manager.AddPak(*pak).has_value());
			std::vector<AssetHandle> seen;
			manager.SetLoadObserver([&seen, &manager](AssetHandle loaded)
			{
				CHECK(manager.GetReferencePath(loaded) == "Assets/Models/Track.glb#mesh:0:Straight");
				seen.push_back(loaded);
			});
			REQUIRE(manager.Load(TrackMesh).has_value());
			REQUIRE(manager.Load(BuiltinAssetHandles::CubeMesh).has_value());
			CHECK_FALSE(manager.Load(AssetHandle(0x0bad0bad0bad0badull)).has_value());
			REQUIRE(manager.Load(TrackMesh).has_value());
			manager.SetLoadObserver({});
			CHECK(seen == std::vector<AssetHandle>{ TrackMesh, TrackMesh });
		}

		TEST_CASE("RuntimeAssetManager: a corrupted entry yields the placeholder and one diagnostic")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			Result<Ref<const PakReader>> pak = PakReader::OpenMemory(MakeGamePak(true), "Game.pak");
			REQUIRE(pak.has_value());
			REQUIRE(manager.AddPak(*pak).has_value());

			Test::ExpectLog expected(LogLevel::Error, "corrupted");
			const AssetRef<MeshData> mesh = manager.GetOrPlaceholder<MeshData>(TrackMesh);
			REQUIRE(mesh != nullptr);
			CHECK(mesh.get() == AssetCast<MeshData>(manager.GetPlaceholder(AssetType::Mesh)).get());
			static_cast<void>(manager.GetOrPlaceholder<MeshData>(TrackMesh));
			CHECK(expected.GetMatchCount() == 1);
			CHECK(manager.GetState(TrackMesh) == AssetState::Failed);
			REQUIRE(manager.GetDiagnostics().size() == 1);
			CHECK(manager.GetDiagnostics().front().Code == AssetImportFailedCode);
		}

		TEST_CASE("RuntimeAssetManager: LoadAsync publishes on the main thread")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			Result<Ref<const PakReader>> pak = PakReader::OpenMemory(MakeGamePak(false), "Game.pak");
			REQUIRE(pak.has_value());
			REQUIRE(manager.AddPak(*pak).has_value());
			JobHandle<AssetRef<Asset>> job = manager.LoadAsync(TrackMesh);
			manager.WaitIdle();
			REQUIRE(job.IsReady());
			CHECK(job.Take().has_value());
			CHECK(manager.GetState(TrackMesh) == AssetState::Loaded);
		}

		TEST_CASE("RuntimeAssetManager: the state is Loading until the main thread publishes")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			REQUIRE(manager.AddPak(OpenPak(MakeGamePak(false), "Game.pak")).has_value());
			// The inline job system decodes inside LoadAsync; the result waits in the main-thread queue.
			JobHandle<AssetRef<Asset>> job = manager.LoadAsync(TrackMesh);
			CHECK(job.IsReady());
			CHECK(manager.GetState(TrackMesh) == AssetState::Loading);
			CHECK(manager.GetVersion(TrackMesh) == 0);
			CHECK(environment.Queue.Drain() == 1);
			CHECK(manager.GetState(TrackMesh) == AssetState::Loaded);
			CHECK(manager.GetVersion(TrackMesh) == 1);
			// A loaded asset completes at once, with the same object.
			JobHandle<AssetRef<Asset>> again = manager.LoadAsync(TrackMesh);
			Result<AssetRef<Asset>> first = job.Take();
			Result<AssetRef<Asset>> second = again.Take();
			REQUIRE(first.has_value());
			REQUIRE(second.has_value());
			CHECK(first->get() == second->get());
			CHECK(manager.GetVersion(TrackMesh) == 1);
		}

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3D, the activation tick's wait): WaitFor drains the
		// main-thread queue while a named load is Loading, waiting for the workers when nothing is posted yet, and asks nothing of
		// the queue once the named loads are published.
		TEST_CASE("RuntimeAssetManager: WaitFor drains the main-thread queue while a named load is Loading")
		{
			for (const uint32_t workers : { 0u, 3u })
			{
				CAPTURE(workers);
				RuntimeEnvironment environment(workers);
				RuntimeAssetManager manager(environment.GetSpecification());
				REQUIRE(manager.AddPak(MakePak("Game.pak", [](PakWriter& writer)
				{
					REQUIRE(writer.Add({ .Handle = TrackMesh, .Type = "Mesh", .Path = "Assets/Models/Track.glb#mesh:0:Straight", .Data = CookMesh(GenerateBuiltinMesh(BuiltinMesh::Plane), 1) })
							.has_value());
					REQUIRE(writer.Add({ .Handle = TrackTexture, .Type = "Texture", .Path = "Assets/Textures/Track.png", .Data = CookTexture(GenerateBuiltinTexture(BuiltinTexture::Checker), 1) })
							.has_value());
				})).has_value());
				JobHandle<AssetRef<Asset>> mesh = manager.LoadAsync(TrackMesh);
				manager.WaitFor(std::array{ TrackMesh });
				CHECK(manager.GetState(TrackMesh) == AssetState::Loaded);
				CHECK(manager.GetVersion(TrackMesh) == 1);
				// Loaded: no drain, so a load nobody named stays Loading until it is named.
				JobHandle<AssetRef<Asset>> texture = manager.LoadAsync(TrackTexture);
				if (workers == 0)
				{
					manager.WaitFor(std::array{ TrackMesh });
					CHECK(manager.GetState(TrackTexture) == AssetState::Loading);
					CHECK(environment.Queue.GetPendingCount() == 1);
				}
				manager.WaitFor(std::array{ TrackMesh, TrackTexture });
				CHECK(manager.GetState(TrackTexture) == AssetState::Loaded);
				CHECK(environment.Queue.GetPendingCount() == 0);
				CHECK(mesh.Take().has_value());
				CHECK(texture.Take().has_value());
			}
		}

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3G; the Runtime's half, EditorAssetManagerTests.cpp holds the
		// editor's): a released pak entry is Unloaded with its version kept; its next Load and LoadAsync decode the same entry at
		// version 1 again. The null handle, a built-in, an unknown handle and a running load are refused.
		TEST_CASE("AssetManager: a released asset is Unloaded, and its next load gives the same data at the same version")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			REQUIRE(manager.AddPak(OpenPak(MakeGamePak(false), "Game.pak")).has_value());
			const Result<AssetRef<Asset>> first = manager.Load(TrackMesh);
			REQUIRE(first.has_value());
			const AssetRef<MeshData> mesh = AssetCast<MeshData>(*first);
			REQUIRE(mesh != nullptr);

			const uint64_t revision = manager.GetVersionRevision();
			REQUIRE(manager.Release(TrackMesh).has_value());
			CHECK(manager.GetState(TrackMesh) == AssetState::Unloaded);
			CHECK(manager.GetVersion(TrackMesh) == 1);
			CHECK(manager.GetVersionRevision() > revision);
			CHECK(manager.Release(TrackMesh).has_value()); // Unloaded: nothing to do

			const Result<AssetRef<Asset>> again = manager.Load(TrackMesh);
			REQUIRE(again.has_value());
			const AssetRef<MeshData> reloaded = AssetCast<MeshData>(*again);
			REQUIRE(reloaded != nullptr);
			CHECK(reloaded != mesh); // decoded again
			CHECK(reloaded->Vertices.size() == mesh->Vertices.size());
			CHECK(reloaded->Indices == mesh->Indices);
			CHECK(manager.GetState(TrackMesh) == AssetState::Loaded);
			CHECK(manager.GetVersion(TrackMesh) == 1);

			REQUIRE(manager.Release(TrackMesh).has_value());
			JobHandle<AssetRef<Asset>> async = manager.LoadAsync(TrackMesh);
			REQUIRE(manager.GetState(TrackMesh) == AssetState::Loading);
			const Status running = manager.Release(TrackMesh);
			REQUIRE_FALSE(running.has_value());
			CHECK(running.error().GetCode() == ErrorCode::InvalidState);
			manager.WaitFor(std::array{ TrackMesh });
			CHECK(manager.GetState(TrackMesh) == AssetState::Loaded);
			CHECK(manager.GetVersion(TrackMesh) == 1);
			CHECK(async.Take().has_value());

			// The W65.3 review's finding 2c: a LoadAsync publication still queued when a synchronous Load published the asset
			// and a release set it back to Unloaded is stale: the release stands.
			REQUIRE(manager.Release(TrackMesh).has_value());
			JobHandle<AssetRef<Asset>> stale = manager.LoadAsync(TrackMesh);
			REQUIRE(stale.IsReady()); // decoded inline, its publication posted and not yet drained
			REQUIRE(manager.Load(TrackMesh).has_value());
			REQUIRE(manager.Release(TrackMesh).has_value());
			environment.Queue.Drain();
			CHECK(manager.GetState(TrackMesh) == AssetState::Unloaded);
			CHECK(stale.Take().has_value());
			CHECK(manager.GetVersion(TrackMesh) == 1);

			const auto refused = [&manager](AssetHandle handle)
			{
				const Status status = manager.Release(handle);
				return status.has_value() ? ErrorCode::Unknown : status.error().GetCode();
			};
			CHECK(refused(AssetHandle()) == ErrorCode::InvalidArgument);
			REQUIRE(manager.Load(BuiltinAssetHandles::CubeMesh).has_value());
			CHECK(refused(BuiltinAssetHandles::CubeMesh) == ErrorCode::InvalidArgument);
			CHECK(manager.GetState(BuiltinAssetHandles::CubeMesh) == AssetState::Loaded);
			CHECK(refused(AssetHandle(0x0123456789abcdefULL)) == ErrorCode::NotFound);
		}

		// ADR 0022 decision 5: a LoadAsync publication is observed on the main thread when it publishes, not when the job
		// decodes; a LoadAsync of a loaded asset completes through Load, which observes it too.
		TEST_CASE("RuntimeAssetManager: the load observer sees a LoadAsync publication when the main thread publishes it")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			REQUIRE(manager.AddPak(OpenPak(MakeGamePak(false), "Game.pak")).has_value());
			std::vector<AssetHandle> seen;
			manager.SetLoadObserver([&seen](AssetHandle loaded)
			{
				seen.push_back(loaded);
			});
			JobHandle<AssetRef<Asset>> job = manager.LoadAsync(TrackMesh);
			CHECK(seen.empty());
			CHECK(environment.Queue.Drain() == 1);
			CHECK(seen == std::vector<AssetHandle>{ TrackMesh });
			CHECK(manager.LoadAsync(TrackMesh).Take().has_value());
			CHECK(manager.LoadAsync(BuiltinAssetHandles::CubeMesh).Take().has_value());
			manager.SetLoadObserver({});
			CHECK(job.Take().has_value());
			CHECK(seen == std::vector<AssetHandle>{ TrackMesh, TrackMesh });
		}

		TEST_CASE("RuntimeAssetManager: Engine.pak and Game.pak are served together, and Resolve accepts every spelling")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			const std::string spirv = "spirv";
			const Ref<const PakReader> enginePak = MakePak("Engine.pak", [&spirv](PakWriter& writer)
			{
				REQUIRE(writer.Add({ .Handle = TestTexture, .Type = "Texture", .Path = "engine://Textures/Test", .Data = CookTexture(GenerateBuiltinTexture(BuiltinTexture::Checker), 1) })
						.has_value());
				REQUIRE(writer.Add({ .Handle = AssetHandle(), .Type = "File", .Path = "Shaders/A.spv", .Data = Buffer(AsBytes(spirv).begin(), AsBytes(spirv).end()) })
						.has_value());
			});
			REQUIRE(manager.AddPak(enginePak).has_value());
			REQUIRE(manager.AddPak(OpenPak(MakeGamePak(false), "Game.pak")).has_value());

			CHECK(manager.Resolve("engine://Textures/Test") == TestTexture);
			CHECK(manager.Resolve("project://Assets/Models/Track.glb#mesh:0:Straight") == TrackMesh);
			CHECK(manager.Resolve("77E1A0C4D2B95F01") == TrackMesh);
			CHECK(manager.Resolve("Assets/Models/Track.glb#mesh:1") == std::nullopt);
			CHECK(manager.Resolve("assets/Models/Track.glb#mesh:0:Straight") == std::nullopt);
			CHECK(manager.Resolve(TrackTexture.ToString()) == std::nullopt);
			CHECK(manager.Resolve("not a reference") == std::nullopt);
			// Plain files are PakMount's, not assets.
			CHECK(manager.Resolve("Shaders/A.spv") == std::nullopt);
			CHECK(manager.GetReferencePath(BuiltinAssetHandles::CubeMesh) == "engine://Meshes/Cube");
			CHECK(manager.GetAssetType(BuiltinAssetHandles::MissingTexture) == AssetType::Texture);
			CHECK(manager.GetAssetType(TrackTexture) == AssetType::None);
			CHECK(manager.GetReferencePath(TrackTexture).empty());
			CHECK(manager.GetState(TrackTexture) == AssetState::Unloaded);

			Result<AssetRef<Asset>> texture = manager.Load(TestTexture);
			REQUIRE_MESSAGE(texture.has_value(), texture.error().ToString());
			CHECK(AssetCast<TextureData>(*texture) != nullptr);
		}

		TEST_CASE("RuntimeAssetManager: a refused pak adds nothing")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			REQUIRE(manager.AddPak(OpenPak(MakeGamePak(false), "Game.pak")).has_value());
			// A new handle at a path the first pak serves: refused as a whole, naming both paks.
			const Ref<const PakReader> conflicting = MakePak("Patch.pak", [](PakWriter& writer)
			{
				REQUIRE(writer.Add({ .Handle = TrackTexture, .Type = "Texture", .Path = "Assets/Models/Track.png", .Data = CookTexture(GenerateBuiltinTexture(BuiltinTexture::White), 1) })
						.has_value());
				REQUIRE(writer.Add({ .Handle = AssetHandle(0x1234), .Type = "Mesh", .Path = "Assets/Models/Track.glb#mesh:0:Straight", .Data = CookMesh(GenerateBuiltinMesh(BuiltinMesh::Cube), 1) })
						.has_value());
			});
			const Status added = manager.AddPak(conflicting);
			REQUIRE_FALSE(added.has_value());
			CHECK(added.error().GetCode() == ErrorCode::AlreadyExists);
			CHECK(added.error().ToString().contains("Patch.pak"));
			CHECK(added.error().ToString().contains("Game.pak"));
			CHECK(manager.Resolve("Assets/Models/Track.png") == std::nullopt);
			CHECK(manager.GetAssetType(TrackTexture) == AssetType::None);
		}

		TEST_CASE("RuntimeAssetManager: null, unknown and unloadable handles fail with their codes")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			const std::string bytecode = "luau";
			const Ref<const PakReader> gamePak = MakePak("Game.pak", [&bytecode](PakWriter& writer)
			{
				REQUIRE(writer.Add({ .Handle = PlayerScript, .Type = "Script", .Path = "Assets/Scripts/Player.luau", .Data = WriteCookedArtifact(AssetType::Script, 1, 1, AsBytes(bytecode)) })
						.has_value());
			});
			REQUIRE(manager.AddPak(gamePak).has_value());

			Result<AssetRef<Asset>> null = manager.Load(AssetHandle());
			REQUIRE_FALSE(null.has_value());
			CHECK(null.error().GetCode() == ErrorCode::InvalidArgument);
			Result<AssetRef<Asset>> unknown = manager.Load(TrackTexture);
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetCode() == ErrorCode::NotFound);
			CHECK(manager.GetDiagnostics().empty());

			// The script loader rejects this payload's unsupported compiler ABI. The failed load is remembered and logged once.
			CHECK(manager.GetAssetType(PlayerScript) == AssetType::Script);
			Test::ExpectLog expected(LogLevel::Error, "Assets/Scripts/Player.luau");
			Result<AssetRef<Asset>> script = manager.Load(PlayerScript);
			REQUIRE_FALSE(script.has_value());
			CHECK(script.error().GetCode() == ErrorCode::UnsupportedVersion);
			CHECK(script.error().ToString().contains(PlayerScript.ToString()));
			Result<AssetRef<Asset>> remembered = manager.Load(PlayerScript);
			REQUIRE_FALSE(remembered.has_value());
			CHECK(remembered.error().GetCode() == ErrorCode::UnsupportedVersion);
			CHECK(manager.GetState(PlayerScript) == AssetState::Failed);
			CHECK(expected.GetMatchCount() == 1);
			REQUIRE(manager.GetDiagnostics().size() == 1);
			CHECK(manager.GetDiagnostics().front().Path == "Assets/Scripts/Player.luau");
		}

		TEST_CASE("RuntimeAssetManager: audio clips load from paks, and a broken one yields a diagnostic and the silent clip")
		{
			RuntimeEnvironment environment;
			RuntimeAssetManager manager(environment.GetSpecification());
			AudioClipData tone = CreateSilentAudioClip();
			tone.Bytes[1] = std::byte{ 0x40 };
			const std::string truncated = "RIFF";
			const Ref<const PakReader> gamePak = MakePak("Game.pak", [&tone, &truncated](PakWriter& writer)
			{
				REQUIRE(writer.Add({ .Handle = Music, .Type = "AudioClip", .Path = "Assets/Audio/Music.wav", .Data = CookAudioClip(tone, 1) }).has_value());
				REQUIRE(writer.Add({ .Handle = BrokenSound, .Type = "AudioClip", .Path = "Assets/Audio/Broken.wav", .Data = WriteCookedArtifact(AssetType::AudioClip, 1, 1, AsBytes(truncated)) })
						.has_value());
			});
			REQUIRE(manager.AddPak(gamePak).has_value());

			Result<AssetRef<Asset>> loaded = manager.Load(Music);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<AudioClipData> clip = AssetCast<AudioClipData>(*loaded);
			REQUIRE(clip != nullptr);
			CHECK(clip->Bytes == tone.Bytes);
			CHECK(manager.GetDiagnostics().empty());

			// A missing or broken clip plays the silent clip (§7.2), with one diagnostic.
			Test::ExpectLog expected(LogLevel::Error, "Assets/Audio/Broken.wav");
			const AssetRef<AudioClipData> silent = manager.GetOrPlaceholder<AudioClipData>(BrokenSound);
			REQUIRE(silent != nullptr);
			CHECK(silent.get() == AssetCast<AudioClipData>(manager.GetPlaceholder(AssetType::AudioClip)).get());
			CHECK(silent->FrameCount == 4800);
			CHECK(std::ranges::all_of(silent->Bytes, [](std::byte value)
			{
				return value == std::byte{ 0 };
			}));
			CHECK(expected.GetMatchCount() == 1);
			CHECK(manager.GetState(BrokenSound) == AssetState::Failed);
			REQUIRE(manager.GetDiagnostics().size() == 1);
			CHECK(manager.GetDiagnostics().front().Path == "Assets/Audio/Broken.wav");
		}

		TEST_CASE("RuntimeAssetManager: asynchronous loads on workers publish their results and failures")
		{
			RuntimeEnvironment environment(3);
			RuntimeAssetManager manager(environment.GetSpecification());
			REQUIRE(manager.AddPak(OpenPak(MakeGamePak(true), "Game.pak")).has_value());
			const Ref<const PakReader> enginePak = MakePak("Engine.pak", [](PakWriter& writer)
			{
				REQUIRE(writer.Add({ .Handle = TestTexture, .Type = "Texture", .Path = "engine://Textures/Test", .Data = CookTexture(GenerateBuiltinTexture(BuiltinTexture::Checker), 1) })
						.has_value());
			});
			REQUIRE(manager.AddPak(enginePak).has_value());

			Test::ExpectLog expected(LogLevel::Error, "corrupted");
			JobHandle<AssetRef<Asset>> texture = manager.LoadAsync(TestTexture);
			JobHandle<AssetRef<Asset>> mesh = manager.LoadAsync(TrackMesh);
			JobHandle<AssetRef<Asset>> cube = manager.LoadAsync(BuiltinAssetHandles::CubeMesh);
			manager.WaitIdle();
			CHECK(texture.Take().has_value());
			Result<AssetRef<Asset>> failed = mesh.Take();
			REQUIRE_FALSE(failed.has_value());
			CHECK(failed.error().GetCode() == ErrorCode::Validation);
			CHECK(cube.Take().has_value());
			CHECK(manager.GetState(TestTexture) == AssetState::Loaded);
			CHECK(manager.GetState(TrackMesh) == AssetState::Failed);
			CHECK(manager.GetState(BuiltinAssetHandles::CubeMesh) == AssetState::Loaded);
			CHECK(manager.GetVersion(TestTexture) == 1);
			CHECK(expected.GetMatchCount() == 1);
		}
	}

}
