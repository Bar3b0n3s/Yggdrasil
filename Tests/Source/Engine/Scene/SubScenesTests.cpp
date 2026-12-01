#include "TestsPCH.h"
#include "Engine/Scene/SubScenes.h"

#include "Engine/Asset/AudioClipData.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/AudioReverbZoneComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/AudioSourceEffectsComponent.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/PrefabInstanceComponent.h"
#include "Engine/Scene/Components/PrefabLinkComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SkyComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Prefab.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PlaySession.h"
#include "Support/AudioTestData.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Sub-scenes (M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3; Architecture §5.5, §5.7): an island
// placed under its anchor with derived ids and remapped references, the world's scene settings, the proxy, the cap, and the
// SubScenes phase of a play session: requests, Distance, activations at a fixed tick in every frame grouping, the world pause,
// and an island's bodies and voices coming and going with it.

namespace Engine {

	namespace {

		constexpr AssetHandle IslandHandle{ 0x50b5ce0001 };
		constexpr AssetHandle SecondIslandHandle{ 0x50b5ce0002 };
		constexpr AssetHandle ClipHandle{ 0x50b5ce0003 };

		// An island document: the entities `build` makes in a scratch edit scene, serialized.
		Json MakeIslandDocument(const TypeRegistry& registry, const std::function<void(Scene&)>& build)
		{
			UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0x15a7d);
			const Scope<Scene> island = Scene::Create({ .Name = "Island", .Seed = 0, .Registry = &registry, .IdGenerator = &ids, .Runtime = false });
			build(*island);
			Result<Json> document = SceneSerializer::ToJson(*island);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			return std::move(*document);
		}

		// A harbour root with a beacon child, at world (100, 0, 0).
		void BuildHarbour(Scene& island)
		{
			const Entity harbour = island.CreateEntity("Harbour");
			harbour.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(100.0f, 0.0f, 0.0f);
			});
			static_cast<void>(island.CreateEntity("Beacon", harbour));
			static_cast<void>(island.CreateEntity("Rock"));
		}

		void PublishIsland(Test::InMemoryAssetManager& assets, AssetHandle handle, Json document, std::string path = "Assets/Scenes/Island.scene")
		{
			const Ref<SceneData> data = CreateRef<SceneData>();
			data->Document = CreateRef<const Json>(std::move(document));
			assets.Publish(handle, data, std::move(path));
		}

		// An anchor named `name` at the root of `scene` whose SubScene names `island`.
		Entity AddAnchor(Scene& scene, std::string_view name, AssetHandle island, SubSceneComponent subScene = {})
		{
			const Entity anchor = scene.CreateEntity(name);
			subScene.Scene.SetHandle(island);
			anchor.AddComponent<SubSceneComponent>(subScene);
			return anchor;
		}

		const SubSceneComponent& GetSubScene(PlaySession& session, std::string_view path)
		{
			const Entity anchor = session.GetScene().FindEntityByPath(path);
			REQUIRE(anchor.IsValid());
			return anchor.GetComponent<SubSceneComponent>();
		}

		// SubScene:Load or :Unload of the anchor at `path`, between ticks (the frame phase's world clock: the next tick).
		void RequestFromScript(PlaySession& session, std::string_view path, bool load)
		{
			const std::string source = std::format("Scene.FindByPath(\"{}\").SubScene:{}()", path, load ? "Load" : "Unload");
			const Result<ScriptEvaluation> evaluated = session.GetScripts()->Evaluate(source, {});
			REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
		}

		// One test's world: a script fixture (registry, schemas, an in-memory asset manager) whose edit scene is the world.
		struct SubSceneWorld
		{
			Test::ScriptTestFixture Fixture{ { .Mode = RunModes::Editor, .TestMode = true } };

			[[nodiscard]] PlaySessionSpecification MakeSpecification(PlayMode mode = PlayMode::Play)
			{
				PlaySessionSpecification specification{};
				specification.Registry = &Fixture.GetTypes();
				specification.Assets = &Fixture.GetAssetManager();
				specification.Seed = 11;
				specification.Mode = mode;
				specification.ScriptSchemas = Fixture.GetSchemaSnapshot();
				specification.TestMode = true;
				return specification;
			}

			[[nodiscard]] Scope<PlaySession> Start(const PlaySessionSpecification& specification)
			{
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, Fixture.GetScene());
				REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
				(*started)->SetExtractionEnabled(false);
				return std::move(*started);
			}

			[[nodiscard]] Scope<PlaySession> Start(PlayMode mode = PlayMode::Play) { return Start(MakeSpecification(mode)); }
		};

	}

	TEST_SUITE("Scene")
	{
		// Decision 3B: the island's entities in document order under the anchor, each id Hash64(anchor, its id), roots last
		// children in root order with the runtime-only tag, the State Loaded; a second anchor of the same scene gets other ids.
		TEST_CASE("SubScenes: an island is placed under its anchor with ids derived from the anchor")
		{
			Test::ScriptTestFixture fixture;
			const Json document = MakeIslandDocument(fixture.GetTypes(), BuildHarbour);
			Scene& world = fixture.GetScene();
			const Entity sea = world.CreateEntity("Sea");
			const Entity anchor = AddAnchor(world, "Landfall", IslandHandle);
			static_cast<void>(world.CreateEntity("Existing", anchor));
			const Entity second = AddAnchor(world, "Ridgeback", IslandHandle);

			LoadReport report;
			const Result<SubScenePlacement> placed = PlaceSubScene(world, anchor, document, {}, report);
			REQUIRE_MESSAGE(placed.has_value(), placed.error().ToString());
			const JsonReader entities = *JsonReader(document).FindMember("Entities");
			REQUIRE(placed->Entities.size() == 3);
			for (size_t index = 0; index < placed->Entities.size(); ++index)
			{
				const UUID islandId = *entities.GetElement(index)->FindMember("ID")->ReadUUID();
				CHECK(placed->Entities[index] == DeriveSubSceneEntityID(anchor.GetUUID(), islandId));
				CHECK(DeriveSubSceneEntityID(anchor.GetUUID(), islandId) == UUID(Hash64(anchor.GetUUID().GetValue(), islandId.GetValue())));
			}
			const Entity harbour = world.FindEntityByPath("/Landfall/Harbour");
			const Entity beacon = world.FindEntityByPath("/Landfall/Harbour/Beacon");
			const Entity rock = world.FindEntityByPath("/Landfall/Rock");
			REQUIRE(harbour.IsValid());
			REQUIRE(beacon.IsValid());
			REQUIRE(rock.IsValid());
			CHECK(placed->Roots == std::vector<UUID>{ harbour.GetUUID(), rock.GetUUID() });
			// The roots follow the anchor's own child, in the island's root order, with their local transforms as written.
			CHECK(anchor.GetChildren().size() == 3);
			CHECK(world.FindEntityByID(anchor.GetChildren()[0]).GetName() == "Existing");
			CHECK(harbour.GetComponent<TransformComponent>().Translation == glm::vec3(100.0f, 0.0f, 0.0f));
			CHECK(world.GetRegistry().get<SubSceneMemberTag>(harbour.GetHandle()).Anchor == anchor.GetUUID());
			CHECK(world.GetRegistry().get<SubSceneMemberTag>(harbour.GetHandle()).Root);
			CHECK(world.GetRegistry().get<SubSceneMemberTag>(beacon.GetHandle()).Anchor == anchor.GetUUID());
			CHECK_FALSE(world.GetRegistry().get<SubSceneMemberTag>(beacon.GetHandle()).Root);
			CHECK(anchor.GetComponent<SubSceneComponent>().State == SubSceneState::Loaded);
			std::vector<entt::entity> roots;
			CollectSubSceneRoots(world, anchor.GetUUID(), roots);
			CHECK(roots == std::vector<entt::entity>{ harbour.GetHandle(), rock.GetHandle() });

			// Two anchors may place one scene: other ids.
			const Result<SubScenePlacement> again = PlaceSubScene(world, second, document, {}, report);
			REQUIRE(again.has_value());
			CHECK(world.FindEntityByPath("/Ridgeback/Harbour/Beacon").GetUUID() == DeriveSubSceneEntityID(second.GetUUID(), *entities.GetElement(1)->FindMember("ID")->ReadUUID()));
			CHECK(world.FindEntityByPath("/Ridgeback/Harbour").GetUUID() != harbour.GetUUID());

			// The same island under the same anchor would reuse its ids: refused, nothing changed.
			const size_t count = world.GetEntityCount();
			const Result<SubScenePlacement> twice = PlaceSubScene(world, anchor, document, {}, report);
			REQUIRE_FALSE(twice.has_value());
			CHECK(twice.error().GetCode() == ErrorCode::InvalidState);
			CHECK(world.GetEntityCount() == count);
			// Not an anchor: refused.
			CHECK(PlaceSubScene(world, sea, document, {}, report).error().GetCode() == ErrorCode::InvalidArgument);
		}

		// Decision 3B: EntityRefs inside the island name the placed entities, those out of it stay; a placed prefab member's
		// InstanceRoot names the placed root, its prefab-local id kept.
		TEST_CASE("SubScenes: references inside an island are remapped and references out of it are kept")
		{
			Test::ScriptTestFixture fixture;
			Scene& world = fixture.GetScene();
			const Entity lighthouse = world.CreateEntity("Lighthouse");
			UUID islandGate;
			UUID islandRoot;
			const UUID prefabEntity(0x7777);
			const Json document = MakeIslandDocument(fixture.GetTypes(), [&](Scene& island)
			{
				const Entity gate = island.CreateEntity("Gate");
				islandGate = gate.GetUUID();
				const Entity door = island.CreateEntity("Door");
				door.AddComponent<HingeJointComponent>(HingeJointComponent{ .ConnectedBody = gate.GetUUID() });
				const Entity bell = island.CreateEntity("Bell");
				bell.AddComponent<HingeJointComponent>(HingeJointComponent{ .ConnectedBody = lighthouse.GetUUID() });
				const Entity shed = island.CreateEntity("Shed");
				islandRoot = shed.GetUUID();
				PrefabInstanceComponent instance{};
				instance.Prefab.SetHandle(AssetHandle(0x9999));
				shed.AddComponent<PrefabInstanceComponent>(instance);
				shed.AddComponent<PrefabLinkComponent>(PrefabLinkComponent{ .PrefabEntityID = UUID(0x6666), .InstanceRoot = shed.GetUUID(), .OuterPrefabEntityID = UUID() });
				const Entity roof = island.CreateEntity("Roof", shed);
				roof.AddComponent<PrefabLinkComponent>(PrefabLinkComponent{ .PrefabEntityID = prefabEntity, .InstanceRoot = shed.GetUUID(), .OuterPrefabEntityID = UUID() });
			});
			const Entity anchor = AddAnchor(world, "Landfall", IslandHandle);
			LoadReport report;
			const Result<SubScenePlacement> placed = PlaceSubScene(world, anchor, document, {}, report);
			REQUIRE_MESSAGE(placed.has_value(), placed.error().ToString());
			const Entity gate = world.FindEntityByPath("/Landfall/Gate");
			CHECK(gate.GetUUID() == DeriveSubSceneEntityID(anchor.GetUUID(), islandGate));
			CHECK(world.FindEntityByPath("/Landfall/Door").GetComponent<HingeJointComponent>().ConnectedBody == gate.GetUUID());
			CHECK(world.FindEntityByPath("/Landfall/Bell").GetComponent<HingeJointComponent>().ConnectedBody == lighthouse.GetUUID());
			const Entity shed = world.FindEntityByPath("/Landfall/Shed");
			CHECK(shed.GetUUID() == DeriveSubSceneEntityID(anchor.GetUUID(), islandRoot));
			const PrefabLinkComponent& roofLink = world.FindEntityByPath("/Landfall/Shed/Roof").GetComponent<PrefabLinkComponent>();
			CHECK(roofLink.InstanceRoot == shed.GetUUID());
			CHECK(roofLink.PrefabEntityID == prefabEntity);
			CHECK(shed.GetComponent<PrefabLinkComponent>().InstanceRoot == shed.GetUUID());
		}

		// Decision 3D: the six UniquePerScene components, an Ocean Water and a nested SubScene are the world's; a primary Camera
		// and AudioListener are placed non-primary; everything else is kept, a Rectangle Water included. The world's own settings
		// stay, so no uniqueness check refuses the island.
		TEST_CASE("SubScenes: an island's scene settings are left out and its primary camera and listener demoted")
		{
			Test::ScriptTestFixture fixture;
			Scene& world = fixture.GetScene();
			world.CreateEntity("WorldEnvironment").AddComponent<EnvironmentComponent>();
			const Json document = MakeIslandDocument(fixture.GetTypes(), [](Scene& island)
			{
				const Entity settings = island.CreateEntity("Settings");
				settings.AddComponent<EnvironmentComponent>();
				settings.AddComponent<SkyComponent>();
				settings.AddComponent<FogComponent>();
				settings.AddComponent<WindComponent>();
				island.CreateEntity("Sea").AddComponent<WaterComponent>();
				island.CreateEntity("Pool").AddComponent<WaterComponent>(WaterComponent{ .Shape = WaterShape::Rectangle });
				const Entity camera = island.CreateEntity("IslandCamera");
				camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
				camera.AddComponent<AudioListenerComponent>(AudioListenerComponent{ .Primary = true });
				island.CreateEntity("Spare").AddComponent<CameraComponent>();
			});
			const Entity anchor = AddAnchor(world, "Landfall", IslandHandle);
			LoadReport report;
			REQUIRE(PlaceSubScene(world, anchor, document, {}, report).has_value());
			const Entity settings = world.FindEntityByPath("/Landfall/Settings");
			REQUIRE(settings.IsValid());
			CHECK_FALSE(settings.HasComponent<EnvironmentComponent>());
			CHECK_FALSE(settings.HasComponent<SkyComponent>());
			CHECK_FALSE(settings.HasComponent<FogComponent>());
			CHECK_FALSE(settings.HasComponent<WindComponent>());
			CHECK_FALSE(world.FindEntityByPath("/Landfall/Sea").HasComponent<WaterComponent>());
			CHECK(world.FindEntityByPath("/Landfall/Pool").GetComponent<WaterComponent>().Shape == WaterShape::Rectangle);
			const Entity camera = world.FindEntityByPath("/Landfall/IslandCamera");
			CHECK_FALSE(camera.GetComponent<CameraComponent>().Primary);
			CHECK_FALSE(camera.GetComponent<AudioListenerComponent>().Primary);
			CHECK(world.FindEntityByPath("/Landfall/Spare").HasComponent<CameraComponent>());
			CHECK(world.FindEntityByPath("/WorldEnvironment").HasComponent<EnvironmentComponent>());

			const auto rule = [&fixture](std::string_view component, std::string_view value)
			{
				const ComponentInfo* info = fixture.GetTypes().FindComponent(component);
				REQUIRE(info != nullptr);
				return GetSubSceneSettingRule(*info, *JsonReader::Parse(value));
			};
			CHECK(rule("PostProcess", "{}") == SubSceneSettingRule::LeftOut);
			CHECK(rule("Navigation", "{}") == SubSceneSettingRule::LeftOut);
			CHECK(rule("Water", R"({"Shape":"Ocean"})") == SubSceneSettingRule::LeftOut);
			CHECK(rule("Water", R"({"Shape":"Rectangle"})") == SubSceneSettingRule::Kept);
			CHECK(rule("AudioListener", "{}") == SubSceneSettingRule::Demoted);
			CHECK(rule("AudioListener", R"({"Primary":false})") == SubSceneSettingRule::Kept);
			CHECK(rule("Camera", "{}") == SubSceneSettingRule::Kept);
			CHECK(rule("MeshRenderer", "{}") == SubSceneSettingRule::Kept);
		}

		// Decision 3D: sub-scenes nest one level; the inner anchor's entity is placed without its SubScene.
		TEST_CASE("SubScenes: a nested SubScene is left out")
		{
			Test::ScriptTestFixture fixture;
			const Json document = MakeIslandDocument(fixture.GetTypes(), [](Scene& island)
			{
				AddAnchor(island, "Inner", SecondIslandHandle, SubSceneComponent{ .LoadOnStart = true });
			});
			Scene& world = fixture.GetScene();
			const Entity anchor = AddAnchor(world, "Landfall", IslandHandle);
			LoadReport report;
			REQUIRE(PlaceSubScene(world, anchor, document, {}, report).has_value());
			const Entity inner = world.FindEntityByPath("/Landfall/Inner");
			REQUIRE(inner.IsValid());
			CHECK_FALSE(inner.HasComponent<SubSceneComponent>());
		}

		// Decision 3B: the cap is checked before any entity is made; the session's load sets Failed, logged once, and the next
		// load retries.
		TEST_CASE("SubScenes: a load past the entity cap fails and leaves the scene as it was")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 2 });
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.Project.Simulation.MaxEntities = 3;
			const Scope<PlaySession> session = world.Start(specification);
			const uint64_t before = session->GetScene().GetEntityCount();
			const uint64_t revision = session->GetScene().GetStructureRevision();
			RequestFromScript(*session, "/Landfall", true);
			{
				const Test::ExpectLog failed(LogLevel::Error, "failed to load its island");
				Test::RunTicks(*session, 3);
				CHECK(failed.GetMatchCount() == 1);
			}
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Failed);
			CHECK(session->GetScene().GetEntityCount() == before);
			CHECK(session->GetScene().GetStructureRevision() == revision);
			CHECK_FALSE(session->GetScene().FindEntityByPath("/Landfall/Harbour").IsValid());
			// A load of a Failed anchor retries: Preparing again, and Failed again at the activation.
			RequestFromScript(*session, "/Landfall", true);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
			{
				const Test::ExpectLog failed(LogLevel::Error, "failed to load its island");
				Test::RunTicks(*session, 3);
			}
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Failed);

			// A pure placement past the cap is refused the same way.
			LoadReport report;
			const Result<SubScenePlacement> placed = PlaceSubScene(session->GetScene(), session->GetScene().FindEntityByPath("/Landfall"),
				MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour), SubScenePlacementOptions{ .MaxEntities = 3 }, report);
			REQUIRE_FALSE(placed.has_value());
			CHECK(placed.error().GetCode() == ErrorCode::InvalidState);
			CHECK(session->GetScene().GetEntityCount() == before);
		}

		// Decision 3C: an unload destroys every root (one a script moved out of the anchor included) at the tick's destroy flush;
		// a reload places the same ids, with the island's state as its file holds it.
		TEST_CASE("SubScenes: an unload destroys the island and a reload places the same ids and state")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			const Scope<PlaySession> session = world.Start();
			Scene& scene = session->GetScene();
			const size_t worldCount = scene.GetEntityCount();
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			const UUID harbour = scene.FindEntityByPath("/Landfall/Harbour").GetUUID();
			const UUID rock = scene.FindEntityByPath("/Landfall/Rock").GetUUID();
			const Result<Json> placedState = SceneSerializer::EntityToJson(scene.FindEntityByID(harbour));
			REQUIRE(placedState.has_value());
			// A script moves the rock to the world's root and the harbour; both still go with the island.
			REQUIRE(scene.SetParent(scene.FindEntityByID(rock), Entity()).has_value());
			scene.FindEntityByID(harbour).Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.y = 7.0f;
			});

			RequestFromScript(*session, "/Landfall", false);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloading);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
			CHECK_FALSE(scene.FindEntityByID(harbour).IsValid());
			CHECK_FALSE(scene.FindEntityByID(rock).IsValid());
			CHECK(scene.GetEntityCount() == worldCount);

			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(scene.FindEntityByPath("/Landfall/Harbour").GetUUID() == harbour);
			CHECK(scene.FindEntityByPath("/Landfall/Rock").GetUUID() == rock);
			const Result<Json> reloadedState = SceneSerializer::EntityToJson(scene.FindEntityByID(harbour));
			REQUIRE(reloadedState.has_value());
			CHECK(*reloadedState == *placedState);
		}

		// The lead's W50.1 review, finding 1: an island entity a script moved out of its root's subtree goes at the unload too, so the
		// reload places every id again (it failed with "derived id in use" before).
		TEST_CASE("SubScenes: an unload destroys an island entity a script moved out of its root, and the reload places every id")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			const Scope<PlaySession> session = world.Start();
			Scene& scene = session->GetScene();
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			const UUID beacon = scene.FindEntityByPath("/Landfall/Harbour/Beacon").GetUUID();
			const UUID harbour = scene.FindEntityByPath("/Landfall/Harbour").GetUUID();
			REQUIRE(scene.SetParent(scene.FindEntityByID(beacon), Entity()).has_value());
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 1);
			CHECK_FALSE(scene.FindEntityByID(beacon).IsValid());
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(scene.FindEntityByPath("/Landfall/Harbour/Beacon").GetUUID() == beacon);
			CHECK(scene.FindEntityByPath("/Landfall/Harbour").GetUUID() == harbour);
		}

		// The lead's W50.1 review, finding 1: a world entity never dies with an island; one parented under an island entity moves to
		// the world's root at the unload, keeping its world transform.
		TEST_CASE("SubScenes: a world entity parented under an island entity survives the unload at its world transform")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			static_cast<void>(world.Fixture.GetScene().CreateEntity("Player"));
			const Scope<PlaySession> session = world.Start();
			Scene& scene = session->GetScene();
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			const Entity player = scene.FindEntityByPath("/Player");
			const UUID playerId = player.GetUUID();
			player.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(3.0f, 0.0f, 0.0f);
			});
			REQUIRE(scene.SetParent(player, scene.FindEntityByPath("/Landfall/Harbour"), std::nullopt, false).has_value());
			Test::RunTicks(*session, 1);
			const glm::vec3 before = Test::GetWorldPosition(*session, "/Landfall/Harbour/Player");
			CHECK(before == glm::vec3(103.0f, 0.0f, 0.0f));
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 1);
			const Entity survived = scene.FindEntityByID(playerId);
			REQUIRE(survived.IsValid());
			CHECK_FALSE(survived.GetParent().IsValid());
			CHECK(Test::GetWorldPosition(*session, "/Player") == before);
			CHECK_FALSE(scene.FindEntityByPath("/Landfall/Harbour").IsValid());
		}

		// The lead's W50.1 review, finding 2, and W50.2 review, finding 2: an anchor a script made inside an island goes with the
		// island; when both unload in one tick the inner one is passed by, and so is an inner anchor whose activation is due then.
		TEST_CASE("SubScenes: an anchor inside an island that unloads in the same tick is passed by")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			const Scope<PlaySession> session = world.Start();
			Scene& scene = session->GetScene();
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			SubSceneComponent inner{ .State = SubSceneState::Unloading };
			inner.Scene.SetHandle(IslandHandle);
			scene.FindEntityByPath("/Landfall/Harbour").AddComponent<SubSceneComponent>(inner);
			SubSceneComponent due{ .State = SubSceneState::Preparing, .ActivationTick = 0 };
			due.Scene.SetHandle(IslandHandle);
			scene.FindEntityByPath("/Landfall/Rock").AddComponent<SubSceneComponent>(due);
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
			CHECK_FALSE(scene.FindEntityByPath("/Landfall/Harbour").IsValid());
			CHECK_FALSE(scene.FindEntityByPath("/Landfall/Rock").IsValid());
			CHECK(scene.GetEntityCount() == 1); // the anchor alone: the due activation placed nothing
		}

		// The lead's W50.2 review, finding 2: an island a script placed under one of another island's entities goes with its anchor
		// when the outer island unloads, innermost first, while a world entity parented inside it survives at the world's root; the
		// reload and the inner load then place every id again. Before the fix the inner island was left at the world's root, its
		// ids blocking the inner load ("derived id in use").
		TEST_CASE("SubScenes: an unload takes a loaded nested anchor's island with it")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			PublishIsland(world.Fixture.GetAssetManager(), SecondIslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), [](Scene& island)
			{
				const Entity hut = island.CreateEntity("Hut");
				static_cast<void>(island.CreateEntity("Door", hut));
			}),
				"Assets/Scenes/Cove.scene");
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			static_cast<void>(world.Fixture.GetScene().CreateEntity("Player"));
			const Scope<PlaySession> session = world.Start();
			Scene& scene = session->GetScene();
			const auto loadInner = [&session, &scene]()
			{
				SubSceneComponent inner{ .ActivationDelayTicks = 1 };
				inner.Scene.SetHandle(SecondIslandHandle);
				scene.FindEntityByPath("/Landfall/Harbour").AddComponent<SubSceneComponent>(inner);
				RequestFromScript(*session, "/Landfall/Harbour", true);
				Test::RunTicks(*session, 2);
				REQUIRE(GetSubScene(*session, "/Landfall/Harbour").State == SubSceneState::Loaded);
				return scene.FindEntityByPath("/Landfall/Harbour/Hut/Door").GetUUID();
			};
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			const UUID door = loadInner();
			REQUIRE(door.IsValid());
			REQUIRE(scene.SetParent(scene.FindEntityByPath("/Player"), scene.FindEntityByPath("/Landfall/Harbour/Hut")).has_value());
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
			CHECK_FALSE(scene.FindEntityByID(door).IsValid());
			CHECK_FALSE(scene.FindEntityByPath("/Hut").IsValid());
			const Entity player = scene.FindEntityByPath("/Player");
			REQUIRE(player.IsValid());
			CHECK_FALSE(player.GetParent().IsValid());
			CHECK(scene.GetEntityCount() == 2); // the anchor and the player
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(loadInner() == door);
		}

		// The lead's W50.2 review decision: an entity a script creates under an island's member, a prefab instance included, joins
		// that island and leaves with it, so a script that spawns on each load cannot pile entities up; one created at the world's
		// root stays the world's.
		TEST_CASE("SubScenes: an entity a script creates under an island's entity leaves with the island")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			{
				UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0x5a4c);
				const Scope<Scene> scratch = Scene::Create({ .Name = "Spark", .Seed = 0, .Registry = &world.Fixture.GetTypes(), .IdGenerator = &ids, .Runtime = false });
				const Entity spark = scratch->CreateEntity("Spark");
				static_cast<void>(scratch->CreateEntity("Glow", spark));
				const Result<Prefab> prefab = Prefab::CreateFromEntity(spark, "Spark");
				REQUIRE(prefab.has_value());
				const Result<Json> document = prefab->ToJson();
				REQUIRE(document.has_value());
				const Ref<PrefabData> data = CreateRef<PrefabData>();
				data->Document = CreateRef<const Json>(*document);
				world.Fixture.GetAssetManager().Publish(AssetHandle(0x50b5ce0010), data, "Assets/Spark.prefab");
			}
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			const Scope<PlaySession> session = world.Start();
			Scene& scene = session->GetScene();
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			const Result<ScriptEvaluation> spawned = session->GetScripts()->Evaluate(R"(
local harbour = Scene.FindByPath("/Landfall/Harbour")
Scene.CreateEntity("Crate", harbour)
Scene.Instantiate(Assets.Load("Assets/Spark.prefab"), nil, nil, harbour)
Scene.CreateEntity("Loose")
)",
				{});
			REQUIRE_MESSAGE(spawned.has_value(), (spawned ? "" : spawned.error().ToString()));
			Test::RunTicks(*session, 1);
			const UUID crate = scene.FindEntityByPath("/Landfall/Harbour/Crate").GetUUID();
			const UUID glow = scene.FindEntityByPath("/Landfall/Harbour/Spark/Glow").GetUUID();
			REQUIRE(crate.IsValid());
			REQUIRE(glow.IsValid());
			// The crate, moved to the world's root by a script, still goes with the island.
			REQUIRE(scene.SetParent(scene.FindEntityByID(crate), Entity()).has_value());
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 1);
			CHECK_FALSE(scene.FindEntityByID(crate).IsValid());
			CHECK_FALSE(scene.FindEntityByID(glow).IsValid());
			CHECK_FALSE(scene.FindEntityByPath("/Spark").IsValid());
			CHECK(scene.FindEntityByPath("/Loose").IsValid());
		}

		// Decision 3C (the lead's W50.1 review, finding 3b): the phase passes by an effectively disabled anchor, so its request waits,
		// Preparing, until it is enabled again.
		TEST_CASE("SubScenes: a disabled anchor's request waits until the anchor is enabled")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			const Scope<PlaySession> session = world.Start();
			RequestFromScript(*session, "/Landfall", true);
			session->GetScene().FindEntityByPath("/Landfall").SetActive(false);
			Test::RunTicks(*session, 5);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
			session->GetScene().FindEntityByPath("/Landfall").SetActive(true);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
		}

		// The lead's W50.1 review (its follow-up decisions): State and ActivationTick are runtime state, so an anchor a document
		// holds Loaded (a hand edit, an entity.duplicate of a Loaded anchor in play) starts Unloaded at 0 and loads.
		TEST_CASE("SubScenes: every anchor of a document starts Unloaded, whatever the document holds")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1, .State = SubSceneState::Loaded, .ActivationTick = 7 });
			AddAnchor(world.Fixture.GetScene(), "Cove", IslandHandle, SubSceneComponent{ .LoadOnStart = true, .State = SubSceneState::Failed, .ActivationTick = 9 });
			const Scope<PlaySession> session = world.Start();
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
			CHECK(GetSubScene(*session, "/Landfall").ActivationTick == 0);
			CHECK(GetSubScene(*session, "/Cove").State == SubSceneState::Loaded);
			CHECK(GetSubScene(*session, "/Cove").ActivationTick == 0);
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
		}

		// The lead's W50.1 review (its follow-up decisions; a change of W50.1's choice): a Failed Distance anchor returns to Unloaded
		// once its Source is beyond UnloadDistance, so coming back retries it without a script.
		TEST_CASE("SubScenes: a Failed Distance anchor retries once its Source has left and come back")
		{
			SubSceneWorld world;
			Scene& edit = world.Fixture.GetScene();
			const Entity boat = edit.CreateEntity("Boat");
			AddAnchor(edit, "Nowhere", AssetHandle(),
				SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .LoadDistance = 10.0f, .UnloadDistance = 20.0f, .ActivationDelayTicks = 1 });
			std::optional<Test::ExpectLog> failed;
			failed.emplace(LogLevel::Error, "names no scene");
			const Scope<PlaySession> session = world.Start();
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Nowhere").State == SubSceneState::Failed);
			const auto moveBoat = [&session](float x)
			{
				session->GetScene().FindEntityByPath("/Boat").Patch<TransformComponent>([x](TransformComponent& transform)
				{
					transform.Translation.x = x;
				});
			};
			moveBoat(15.0f); // inside the hysteresis band: still Failed
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Nowhere").State == SubSceneState::Failed);
			moveBoat(25.0f);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Nowhere").State == SubSceneState::Unloaded);
			CHECK(failed->GetMatchCount() == 1);
			moveBoat(0.0f);
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Nowhere").State == SubSceneState::Failed);
			CHECK(failed->GetMatchCount() == 2);
		}

		// The lead's W50.1 review (its follow-up decisions): the unload restores the Proxy's own state from before the load, so a
		// Proxy the game had disabled stays disabled.
		TEST_CASE("SubScenes: the unload restores the proxy's own state from before the load")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			Scene& edit = world.Fixture.GetScene();
			const Entity proxy = edit.CreateEntity("LandfallFar");
			proxy.SetActive(false);
			AddAnchor(edit, "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1, .Proxy = proxy.GetUUID() });
			const Scope<PlaySession> session = world.Start();
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 1);
			CHECK_FALSE(session->GetScene().FindEntityByPath("/LandfallFar").IsActiveSelf());
		}

		// The lead's W50.2 review, finding 3: an island stays placed while its disabled anchor's unload waits, so the unload that
		// runs once the anchor is enabled again restores the Proxy's own state, and an unload cancelled meanwhile keeps the
		// island's count. Before the fix the phase dropped both at the first tick it passed the anchor by.
		TEST_CASE("SubScenes: a disabled anchor's waiting unload keeps its proxy's state and its island's count")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			Scene& edit = world.Fixture.GetScene();
			const Entity proxy = edit.CreateEntity("LandfallFar");
			proxy.SetActive(false);
			AddAnchor(edit, "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1, .Proxy = proxy.GetUUID() });
			const Scope<PlaySession> session = world.Start();
			Scene& scene = session->GetScene();
			const auto setAnchorActive = [&scene](bool active)
			{
				scene.FindEntityByPath("/Landfall").SetActive(active);
			};
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			const uint32_t placed = session->GetSubScenes().CountPlacedEntities(scene);
			CHECK(placed == 3);

			// An unload cancelled while the anchor is disabled: the island keeps its count.
			RequestFromScript(*session, "/Landfall", false);
			setAnchorActive(false);
			Test::RunTicks(*session, 2);
			REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloading);
			RequestFromScript(*session, "/Landfall", true);
			setAnchorActive(true);
			Test::RunTicks(*session, 1);
			REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK(session->GetSubScenes().CountPlacedEntities(scene) == placed);

			// An unload that waits while the anchor is disabled, then runs: the Proxy stays as the game left it.
			RequestFromScript(*session, "/Landfall", false);
			setAnchorActive(false);
			Test::RunTicks(*session, 2);
			setAnchorActive(true);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
			CHECK_FALSE(scene.FindEntityByPath("/LandfallFar").IsActiveSelf());
		}

		// Decision 3C: a fixed-step request at world tick W activates at W + ActivationDelayTicks, and the run ends at one hash,
		// whether each tick runs alone or three run in a frame.
		TEST_CASE("SubScenes: an island loads at its activation tick however the frames group the ticks")
		{
			const auto run = [](uint32_t grouping)
			{
				SubSceneWorld world;
				REQUIRE(world.Fixture.AddScript(AssetHandle(0x50b5c1), "Assets/Scripts/Requester.luau", R"(
local R = {}
function R:OnFixedUpdate(dt)
	if Time.GetTick() == 4 then self.Entity.SubScene:Load() end
end
return Script.Define("Requester", R)
)"));
				PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
				const Entity anchor = AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 5 });
				ScriptSlot slot{};
				slot.Script.SetHandle(AssetHandle(0x50b5c1));
				anchor.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
				const Scope<PlaySession> session = world.Start();
				std::vector<SubSceneState> states;
				for (uint32_t frame = 0; frame < 15 / grouping; ++frame)
				{
					for (uint32_t step = 0; step < grouping; ++step)
					{
						session->FixedStep();
						states.push_back(GetSubScene(*session, "/Landfall").State);
					}
					session->FrameUpdate(FrameTime{ .DeltaTime = 1.0 / 60.0, .UnscaledDeltaTime = 1.0 / 60.0, .Alpha = 1.0, .FrameIndex = frame });
				}
				REQUIRE(session->GetScriptErrors().GetErrors().empty());
				CHECK(GetSubScene(*session, "/Landfall").ActivationTick == 9);
				return std::pair(states, session->ComputeStateHash());
			};
			const auto [alone, aloneHash] = run(1);
			const auto [grouped, groupedHash] = run(3);
			CHECK(alone == grouped);
			CHECK(aloneHash == groupedHash);
			// Ticks 0 to 3 Unloaded, 4 (the request) to 8 Preparing, 9 (the activation) on Loaded.
			REQUIRE(alone.size() == 15);
			CHECK(alone[3] == SubSceneState::Unloaded);
			CHECK(alone[4] == SubSceneState::Preparing);
			CHECK(alone[8] == SubSceneState::Preparing);
			CHECK(alone[9] == SubSceneState::Loaded);
		}

		// Decision 3C step 1: squared world distances from Source to Center, LoadDistance to load and UnloadDistance (above
		// it, the hysteresis) to unload.
		TEST_CASE("SubScenes: a Distance anchor loads inside LoadDistance and unloads beyond UnloadDistance")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			Scene& edit = world.Fixture.GetScene();
			const Entity boat = edit.CreateEntity("Boat");
			boat.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.0f, 200.0f);
			});
			AddAnchor(edit, "Landfall", IslandHandle,
				SubSceneComponent{ .Mode = SubSceneMode::Distance, .Source = boat.GetUUID(), .Center = glm::vec3(0.0f, 0.0f, 50.0f), .LoadDistance = 100.0f, .UnloadDistance = 120.0f, .ActivationDelayTicks = 1 });
			const Scope<PlaySession> session = world.Start();
			const auto moveBoat = [&session](float z)
			{
				session->GetScene().FindEntityByPath("/Boat").Patch<TransformComponent>([z](TransformComponent& transform)
				{
					transform.Translation.z = z;
				});
			};
			// 150 m from Center: beyond LoadDistance, so not a start island.
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
			moveBoat(149.0f); // 99 m
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			moveBoat(165.0f); // 115 m: inside the hysteresis band
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			moveBoat(171.0f); // 121 m
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
			CHECK_FALSE(session->GetScene().FindEntityByPath("/Landfall/Harbour").IsValid());
		}

		// Decision 3B and 3C: the engine disables the Proxy at the placement and enables it at the unload.
		TEST_CASE("SubScenes: the proxy is disabled while its island is loaded")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			Scene& edit = world.Fixture.GetScene();
			const Entity proxy = edit.CreateEntity("LandfallFar");
			AddAnchor(edit, "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1, .Proxy = proxy.GetUUID() });
			const Scope<PlaySession> session = world.Start();
			const auto proxyActive = [&session]()
			{
				return session->GetScene().FindEntityByPath("/LandfallFar").IsActiveSelf();
			};
			CHECK(proxyActive());
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
			CHECK(proxyActive());
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
			CHECK_FALSE(proxyActive());
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 1);
			CHECK(proxyActive());
		}

		// Decision 3C: the SubScenes phase is a world phase: while the world is paused a request waits Preparing and nothing is
		// placed or destroyed; the world's clock holds, so the activation tick comes after the resume.
		TEST_CASE("SubScenes: the world pause holds requests and activations")
		{
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), BuildHarbour));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 2 });
			const Scope<PlaySession> session = world.Start();
			Test::RunTicks(*session, 3);
			REQUIRE(session->RequestWorldPause(true).has_value());
			RequestFromScript(*session, "/Landfall", true);
			const uint32_t activation = GetSubScene(*session, "/Landfall").ActivationTick;
			CHECK(activation == session->GetWorldTick() + 2);
			Test::RunTicks(*session, 10);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
			CHECK_FALSE(session->GetScene().FindEntityByPath("/Landfall/Harbour").IsValid());
			REQUIRE(session->RequestWorldPause(false).has_value());
			Test::RunTicks(*session, 2);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Preparing);
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);

			// An unload waits for the world too.
			REQUIRE(session->RequestWorldPause(true).has_value());
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 5);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloading);
			CHECK(session->GetScene().FindEntityByPath("/Landfall/Harbour").IsValid());
			REQUIRE(session->RequestWorldPause(false).has_value());
			Test::RunTicks(*session, 1);
			CHECK(GetSubScene(*session, "/Landfall").State == SubSceneState::Unloaded);
		}

		// Decision 3F: an island's colliders get bodies in its activation tick's start flush (a raycast hits them before that
		// tick's OnFixedUpdate) and lose them at its unload's destroy flush; in Simulate they come at PhysicsPreStep's rebuild.
		TEST_CASE("PhysicsSystem: an island's bodies come with it and go with it")
		{
			for (const PlayMode mode : { PlayMode::Play, PlayMode::Simulate })
			{
				const bool play = mode == PlayMode::Play;
				CAPTURE(play);
				SubSceneWorld world;
				PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), [](Scene& island)
				{
					static_cast<void>(Test::AddBoxBody(island, "Quay", glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(5.0f, 0.5f, 5.0f), BodyType::Static));
				}));
				AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .LoadOnStart = false, .ActivationDelayTicks = 1 });
				const Scope<PlaySession> session = world.Start(mode);
				const uint32_t bodies = session->GetPhysics().GetStats().BodyCount;
				const auto hits = [&session]()
				{
					const Result<std::optional<PhysicsRaycastHit>> hit = session->GetPhysics().Raycast(glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 50.0f);
					REQUIRE(hit.has_value());
					return hit->has_value();
				};
				CHECK_FALSE(hits());
				if (mode == PlayMode::Play)
					RequestFromScript(*session, "/Landfall", true);
				else
				{
					// Simulate has no scripts: the anchor goes Distance with its Source at its Center.
					Entity anchor = session->GetScene().FindEntityByPath("/Landfall");
					anchor.Patch<SubSceneComponent>([&anchor](SubSceneComponent& subScene)
					{
						subScene.Mode = SubSceneMode::Distance;
						subScene.Source = anchor.GetUUID();
					});
				}
				Test::RunTicks(*session, 3);
				REQUIRE(GetSubScene(*session, "/Landfall").State == SubSceneState::Loaded);
				CHECK(session->GetPhysics().GetStats().BodyCount == bodies + 1);
				CHECK(hits());
				if (mode == PlayMode::Play)
				{
					RequestFromScript(*session, "/Landfall", false);
					Test::RunTicks(*session, 1);
					CHECK(session->GetPhysics().GetStats().BodyCount == bodies);
					CHECK_FALSE(hits());
				}
			}
		}

		// Decision 3F: an island's PlayOnStart source starts at the first AudioUpdate after its activation (a source created after
		// Start) and its voice goes at the unload.
		TEST_CASE("AudioSystem: an island's PlayOnStart sources start after its activation and stop at its unload")
		{
			VirtualFileSystem vfs;
			Result<Scope<AudioEngine>> engine = AudioEngine::Create({ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, vfs);
			REQUIRE_MESSAGE(engine.has_value(), engine.error().ToString());
			SubSceneWorld world;
			world.Fixture.GetAssetManager().Publish(ClipHandle, CreateRef<AudioClipData>(CreateSilentAudioClip()));
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), [](Scene& island)
			{
				AudioSourceComponent source{};
				source.Clip.SetHandle(ClipHandle);
				source.Loop = true;
				source.PlayOnStart = true;
				island.CreateEntity("Surf").AddComponent<AudioSourceComponent>(source);
			}));
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.Audio = engine->get();
			specification.OwnsAudioTime = true;
			const Scope<PlaySession> session = world.Start(specification);
			Test::RunTicks(*session, 2);
			const uint32_t voices = (*engine)->GetStats().LiveVoices;
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 2);
			const Entity surf = session->GetScene().FindEntityByPath("/Landfall/Surf");
			REQUIRE(surf.IsValid());
			CHECK(session->GetAudioSystem()->IsPlaying(surf));
			CHECK((*engine)->GetStats().LiveVoices == voices + 1);
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 1);
			CHECK((*engine)->GetStats().LiveVoices == voices);
		}

		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3G): an island's zones are entities of the session's
		// scene, joining the listener's blend after its activation and leaving it at its unload.
		TEST_CASE("AudioSystem: an island's reverb zones join the listener's blend at its activation and leave it at its unload")
		{
			VirtualFileSystem vfs;
			Result<Scope<AudioEngine>> engine = AudioEngine::Create({ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, vfs);
			REQUIRE_MESSAGE(engine.has_value(), engine.error().ToString());
			SubSceneWorld world;
			PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), [](Scene& island)
			{
				island.CreateEntity("Grotto").AddComponent<AudioReverbZoneComponent>(
					AudioReverbZoneComponent{ .Shape = AudioZoneShape::Sphere, .Radius = 50.0f, .BlendDistance = 1.0f, .Preset = AudioReverbPreset::Cave });
			}));
			world.Fixture.GetScene().CreateEntity("Ears").AddComponent<AudioListenerComponent>();
			AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .ActivationDelayTicks = 1 });
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.Audio = engine->get();
			specification.OwnsAudioTime = true;
			const Scope<PlaySession> session = world.Start(specification);
			Test::RunTicks(*session, 2);
			REQUIRE(session->GetAudioSystem() != nullptr);
			CHECK(session->GetAudioSystem()->GetReverb().Zones.empty());
			CHECK(session->GetAudioSystem()->GetReverb().Settings.Wet == 0.0f);
			RequestFromScript(*session, "/Landfall", true);
			Test::RunTicks(*session, 3);
			const Entity grotto = session->GetScene().FindEntityByPath("/Landfall/Grotto");
			REQUIRE(grotto.IsValid());
			CHECK(session->GetAudioSystem()->GetReverb().Zones == std::vector<AudioZoneWeight>{ { grotto.GetUUID(), 1.0f } });
			CHECK(session->GetAudioSystem()->GetReverb().Settings == GetAudioReverbPreset(AudioReverbPreset::Cave));
			CHECK((*engine)->GetReverb() == GetAudioReverbPreset(AudioReverbPreset::Cave));
			RequestFromScript(*session, "/Landfall", false);
			Test::RunTicks(*session, 2);
			CHECK(session->GetAudioSystem()->GetReverb().Zones.empty());
			CHECK(session->GetAudioSystem()->GetReverb().Settings.Wet == 0.0f);
			CHECK((*engine)->GetReverb().Wet == 0.0f);
		}

		// Decision 3G: an island source's RandomStartOffset follows its derived id (DeriveSubSceneEntityID), so two anchors
		// placing one island start their copies at different phases, the same in every session.
		TEST_CASE("AudioSystem: an island's RandomStartOffset sources start at phases of their derived ids, one per anchor")
		{
			const auto run = []()
			{
				VirtualFileSystem vfs;
				Result<Scope<AudioEngine>> engine = AudioEngine::Create({ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, vfs);
				REQUIRE_MESSAGE(engine.has_value(), engine.error().ToString());
				SubSceneWorld world;
				const Ref<AudioClipData> clip = CreateRef<AudioClipData>();
				clip->Encoding = AudioClipEncoding::Pcm16;
				clip->FrameCount = 48000;
				clip->Bytes = Test::MakeTonePcm16Bytes({ .FrameCount = 48000 });
				world.Fixture.GetAssetManager().Publish(ClipHandle, clip);
				PublishIsland(world.Fixture.GetAssetManager(), IslandHandle, MakeIslandDocument(world.Fixture.GetTypes(), [](Scene& island)
				{
					AudioSourceComponent source{};
					source.Clip.SetHandle(ClipHandle);
					source.Loop = true;
					source.PlayOnStart = true;
					Entity surf = island.CreateEntity("Surf");
					surf.AddComponent<AudioSourceComponent>(source);
					surf.AddComponent<AudioSourceEffectsComponent>(AudioSourceEffectsComponent{ .RandomStartOffset = true });
				}));
				AddAnchor(world.Fixture.GetScene(), "Landfall", IslandHandle, SubSceneComponent{ .LoadOnStart = true });
				AddAnchor(world.Fixture.GetScene(), "Ridgeback", IslandHandle, SubSceneComponent{ .LoadOnStart = true });
				PlaySessionSpecification specification = world.MakeSpecification();
				specification.Audio = engine->get();
				specification.OwnsAudioTime = true;
				const Scope<PlaySession> session = world.Start(specification);
				Test::RunTicks(*session, 3);
				std::vector<uint64_t> frames;
				for (const std::string_view path : { "/Landfall/Surf", "/Ridgeback/Surf" })
				{
					const Entity surf = session->GetScene().FindEntityByPath(path);
					REQUIRE(surf.IsValid());
					const std::optional<AudioVoiceInfo> voice = session->GetAudioSystem()->GetSourceVoice(surf);
					REQUIRE(voice.has_value());
					CHECK(voice->StartFrame == Hash64(surf.GetUUID().GetValue(), ClipHandle.GetValue()) % 48000);
					frames.push_back(voice->StartFrame);
				}
				return frames;
			};
			const std::vector<uint64_t> first = run();
			REQUIRE(first.size() == 2);
			CHECK(first[0] != first[1]);
			CHECK(run() == first);
		}
	}

}
