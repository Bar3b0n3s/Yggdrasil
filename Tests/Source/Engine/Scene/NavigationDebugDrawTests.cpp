#include "TestsPCH.h"
#include "Engine/Scene/NavigationDebugDraw.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderAnnotations.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/AutomationTestClient.h"
#include "Support/ExpectLog.h"
#include "Support/NavigationTestScene.h"
#include "Support/TempDirectory.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The navigation view (Scene/NavigationDebugDraw.h; Docs/Decisions/0045-m30-navigation.md decision 12): the baked mesh's
// polygon edges, and their way into a view through RenderViewFlags::Navigation and AppendRenderAnnotations. M73
// (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3G): the passages in their state's colour.

namespace Engine {

	namespace {

		// Bakes the arena into the active scene and returns its mesh.
		AssetRef<NavMeshData> BakeArena(Test::AutomationFixture& setup)
		{
			static_cast<void>(Test::AddNavigationArena(setup.GetEditor().GetScene()));
			const Result<Json> baked = setup.Call("navigation.bake", Json::object());
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			const AssetHandle handle = setup.GetEditor().GetScene().FindEntityByPath("/Navigation").GetComponent<NavigationComponent>().NavMesh.GetHandle();
			const Result<AssetRef<Asset>> loaded = setup.GetEditor().GetAssets().Load(handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			AssetRef<NavMeshData> mesh = AssetCast<NavMeshData>(*loaded);
			REQUIRE(mesh != nullptr);
			return mesh;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("NavigationDebugDraw: the view draws every polygon edge of each agent type once, above its vertices, in its agent type's colour")
		{
			Test::AutomationFixture setup("NavigationDebugDrawEdges");
			const AssetRef<NavMeshData> mesh = BakeArena(setup);
			// Recast's polygons name each other across a shared edge, so the view draws every border edge and half of the
			// edges between polygons of a tile; the arena's floor lies on the four 51.2 m tiles that meet at the origin (M51),
			// whose portals to one another are drawn once, from the lower tile in grid order (the +X and +Z ones).
			size_t expected = 0;
			size_t portals = 0;
			for (const NavMeshAgent& agent : mesh->Agents)
			{
				REQUIRE(agent.Tiles.size() == 4);
				size_t borders = 0;
				size_t shared = 0;
				for (const NavMeshTile& tile : agent.Tiles)
				{
					for (size_t polygon = 0; polygon < tile.GetPolygonCount(); ++polygon)
					{
						for (uint32_t edge = 0; edge < GetNavMeshPolygonVertexCount(tile, polygon); ++edge)
						{
							const uint16_t neighbour = tile.Polygons[polygon * 2 * tile.VerticesPerPolygon + tile.VerticesPerPolygon + edge];
							if (neighbour == NavMeshNullIndex)
								++borders;
							else if (!IsNavMeshPortal(neighbour))
								++shared;
							else if ((neighbour & ~NavMeshPortalFlag) == NavMeshPortalPlusX || (neighbour & ~NavMeshPortalFlag) == NavMeshPortalPlusZ)
								++portals;
						}
					}
				}
				REQUIRE(shared % 2 == 0);
				expected += borders + shared / 2;
			}
			CHECK(portals > 0);
			expected += portals;

			DebugDrawList debug;
			const size_t lines = AppendNavigationDebugDraw(setup.GetEditor().GetScene(), setup.GetEditor().GetAssets(), debug);
			CHECK(lines == expected);
			REQUIRE(debug.GetSize() == expected);
			// The first line: the first tile's polygon 0's first edge of the first agent type, lifted.
			const NavMeshAgent& small = mesh->Agents[0];
			const NavMeshTile& tile = small.Tiles[0];
			const DebugLine* first = std::get_if<DebugLine>(&debug.GetCommands()[0].Shape);
			REQUIRE(first != nullptr);
			CHECK(first->From == GetNavMeshVertexPosition(small, tile, tile.Polygons[0]) + glm::vec3(0.0f, NavigationDebugLift, 0.0f));
			CHECK(first->To == GetNavMeshVertexPosition(small, tile, tile.Polygons[1]) + glm::vec3(0.0f, NavigationDebugLift, 0.0f));
			size_t agentLines[2] = {};
			for (const DebugDrawCommand& command : debug.GetCommands())
			{
				REQUIRE(std::holds_alternative<DebugLine>(command.Shape));
				CHECK(command.Duration == 0.0f);
				CHECK(command.Depth == DebugDepthMode::Tested);
				const bool smallColor = glm::vec3(command.Color) == glm::vec3(GetNavigationDebugColor(0, true));
				CHECK((smallColor || glm::vec3(command.Color) == glm::vec3(GetNavigationDebugColor(1, true))));
				// Borders opaque, edges between two polygons at 40 %.
				CHECK((command.Color.a == 1.0f || command.Color.a == 0.4f));
				CHECK(command.Color.a == GetNavigationDebugColor(0, command.Color.a == 1.0f).a);
				++agentLines[smallColor ? 0 : 1];
			}
			CHECK(agentLines[0] > 0);
			CHECK(agentLines[1] > 0);
			CHECK(GetNavigationDebugColor(0, true) != GetNavigationDebugColor(1, true));
		}

		TEST_CASE("NavigationDebugDraw: nothing is drawn without a Navigation component, without a mesh or for a disabled one")
		{
			Test::AutomationFixture setup("NavigationDebugDrawNothing");
			Scene& scene = setup.GetEditor().GetScene();
			AssetManager& assets = setup.GetEditor().GetAssets();
			DebugDrawList debug;
			CHECK(AppendNavigationDebugDraw(scene, assets, debug) == 0);
			static_cast<void>(BakeArena(setup));
			Entity navigation = scene.FindEntityByPath("/Navigation");
			navigation.SetActive(false);
			CHECK(AppendNavigationDebugDraw(scene, assets, debug) == 0);
			navigation.SetActive(true);
			navigation.Patch<NavigationComponent>([](NavigationComponent& component)
			{
				component.NavMesh.SetHandle(AssetHandle{});
			});
			CHECK(AppendNavigationDebugDraw(scene, assets, debug) == 0);
			CHECK(debug.IsEmpty());
		}

		// The review of W30.2: a snapshot's Alpha is the interpolation alpha its poses were extracted at, never an opacity, and
		// the baked mesh has no pose, so a view between two ticks draws it as one at a tick does.
		TEST_CASE("RenderAnnotations: the navigation mesh is drawn at its full colour whatever the snapshot's interpolation alpha")
		{
			Test::AutomationFixture setup("NavigationDebugDrawAlpha");
			static_cast<void>(BakeArena(setup));
			Scene& scene = setup.GetEditor().GetScene();
			Entity camera = scene.CreateEntity("Camera");
			camera.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 18.0f, 22.0f);
			});
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			TransformSystem::Update(scene);
			std::vector<DebugDrawCommand> drawn[2];
			for (const size_t view : { 0, 1 })
			{
				RenderExtractionRequest request{ .Width = 64, .Height = 48, .Alpha = view == 0 ? 1.0f : 0.25f };
				request.Flags = RenderViewFlags::Navigation;
				Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				REQUIRE(snapshot->Alpha == request.Alpha);
				REQUIRE(AppendRenderAnnotations(scene, setup.GetEditor().GetAssets(), PhysicsLayerTable(), nullptr, *snapshot).has_value());
				const std::span<const DebugDrawCommand> commands = snapshot->AnnotationDraw.GetCommands();
				drawn[view].assign(commands.begin(), commands.end());
			}
			REQUIRE_FALSE(drawn[0].empty());
			CHECK(drawn[1] == drawn[0]);
			for (const DebugDrawCommand& command : drawn[1])
				CHECK((command.Color.a == GetNavigationDebugColor(0, true).a || command.Color.a == GetNavigationDebugColor(0, false).a));
		}

		TEST_CASE("RenderAnnotations: the Navigation flag appends the navigation mesh, and the extraction accepts it")
		{
			Test::AutomationFixture setup("NavigationDebugDrawAnnotations");
			static_cast<void>(BakeArena(setup));
			Scene& scene = setup.GetEditor().GetScene();
			Entity camera = scene.CreateEntity("Camera");
			camera.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 18.0f, 22.0f);
			});
			camera.AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			TransformSystem::Update(scene);
			DebugDrawList lines;
			const size_t expected = AppendNavigationDebugDraw(scene, setup.GetEditor().GetAssets(), lines);
			REQUIRE(expected > 0);

			for (const bool shown : { false, true })
			{
				CAPTURE(shown);
				RenderExtractionRequest request{ .Width = 64, .Height = 48 };
				request.Flags = shown ? RenderViewFlags::Navigation : RenderViewFlags::None;
				Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, request);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				REQUIRE(snapshot->HasCamera);
				REQUIRE(AppendRenderAnnotations(scene, setup.GetEditor().GetAssets(), PhysicsLayerTable(), nullptr, *snapshot).has_value());
				CHECK(snapshot->AnnotationDraw.GetSize() == (shown ? expected : 0));
			}
			// A flag past Navigation is still unknown.
			RenderExtractionRequest unknown{ .Width = 64, .Height = 48 };
			unknown.Flags = static_cast<RenderViewFlags>(1U << 8);
			CHECK_FALSE(ExtractRenderSnapshot(scene, unknown).has_value());
		}

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3H): each baked link as an arc of 8 segments in its agent
		// type's colour (two more lines of an arrowhead when one-way), then each authored NavLink as a white arc, so a link the
		// bake left out still shows, then the polygons (each tile's, a portal once): the links first since ADR 0079 decision
		// 1, item 1(b).
		TEST_CASE("NavigationDebugDraw: the view draws each tile's polygons, each portal once, and baked and authored links as arcs")
		{
			Test::AutomationFixture setup("NavigationDebugDrawLinks");
			Scene& scene = setup.GetEditor().GetScene();
			static_cast<void>(Test::AddNavigationRidge(scene, { 0.0f, 64.0f, 128.0f }));
			static_cast<void>(Test::AddNavLink(scene, "Leap", glm::vec3(62.0f, 0.0f, 7.0f), glm::vec3(66.0f, 2.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" }));
			static_cast<void>(Test::AddNavLink(scene, "Drop", glm::vec3(66.0f, 2.0f, 9.0f), glm::vec3(62.0f, 0.0f, 9.0f),
				NavLinkComponent{ .Bidirectional = false, .AgentTypes = { "Goat" }, .Kind = "Drop" }));
			static_cast<void>(Test::AddNavLink(scene, "Floating", glm::vec3(62.0f, 0.0f, 5.0f), glm::vec3(66.0f, 7.0f, 5.0f), NavLinkComponent{}));
			const Result<Json> baked = setup.Call("navigation.bake", Json::object());
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			const AssetHandle handle = scene.FindEntityByPath("/Navigation").GetComponent<NavigationComponent>().NavMesh.GetHandle();
			const Result<AssetRef<Asset>> loaded = setup.GetEditor().GetAssets().Load(handle);
			REQUIRE(loaded.has_value());
			const AssetRef<NavMeshData> mesh = AssetCast<NavMeshData>(*loaded);
			REQUIRE(mesh != nullptr);
			// The polygons' lines: every border, half the edges between polygons of a tile, each portal to a held tile once.
			size_t polygonLines = 0;
			size_t bakedArcLines = 0;
			for (const NavMeshAgent& agent : mesh->Agents)
			{
				size_t shared = 0;
				for (const NavMeshTile& tile : agent.Tiles)
				{
					for (size_t polygon = 0; polygon < tile.GetPolygonCount(); ++polygon)
					{
						for (uint32_t edge = 0; edge < GetNavMeshPolygonVertexCount(tile, polygon); ++edge)
						{
							const uint16_t neighbour = tile.Polygons[polygon * 2 * tile.VerticesPerPolygon + tile.VerticesPerPolygon + edge];
							if (neighbour == NavMeshNullIndex)
								++polygonLines;
							else if (!IsNavMeshPortal(neighbour))
								++shared;
							else
							{
								const uint16_t side = static_cast<uint16_t>(neighbour & ~NavMeshPortalFlag);
								const int32_t x = tile.X + (side == NavMeshPortalMinusX ? -1 : (side == NavMeshPortalPlusX ? 1 : 0));
								const int32_t z = tile.Z + (side == NavMeshPortalMinusZ ? -1 : (side == NavMeshPortalPlusZ ? 1 : 0));
								const bool held = std::any_of(agent.Tiles.begin(), agent.Tiles.end(), [x, z](const NavMeshTile& other)
								{
									return other.X == x && other.Z == z;
								});
								const bool facesLower = side == NavMeshPortalMinusX || side == NavMeshPortalMinusZ;
								polygonLines += !held || !facesLower ? 1 : 0;
							}
						}
					}
					for (const NavMeshTileLink& link : tile.Links)
						bakedArcLines += NavigationDebugArcSegments + (link.Bidirectional ? 0 : 2);
				}
				polygonLines += shared / 2;
			}
			// Goat: Leap and Drop; Crab: Leap.
			CHECK(bakedArcLines == 3 * NavigationDebugArcSegments + 2);
			// Authored: Leap, Drop (one-way) and Floating.
			const size_t authoredLines = 3 * NavigationDebugArcSegments + 2;
			DebugDrawList debug;
			const size_t lines = AppendNavigationDebugDraw(scene, setup.GetEditor().GetAssets(), debug);
			CHECK(lines == polygonLines + bakedArcLines + authoredLines);
			REQUIRE(debug.GetSize() == lines);
			// The first lines are the baked arcs, in their agent type's colour.
			const std::span<const DebugDrawCommand> commands = debug.GetCommands();
			CHECK(glm::vec3(commands[0].Color) == glm::vec3(GetNavigationDebugColor(0, true)));
			// Then the authored arcs, white; the first of them starts at Leap's entity, lifted.
			const DebugLine* authored = std::get_if<DebugLine>(&commands[bakedArcLines].Shape);
			REQUIRE(authored != nullptr);
			CHECK(commands[bakedArcLines].Color == NavigationDebugAuthoredLinkColor);
			CHECK(commands[bakedArcLines + authoredLines - 1].Color == NavigationDebugAuthoredLinkColor);
			CHECK(authored->From == glm::vec3(62.0f, NavigationDebugLift, 7.0f));
			// The arc rises above the line between its ends at its middle.
			const DebugLine* middle = std::get_if<DebugLine>(&commands[bakedArcLines + NavigationDebugArcSegments / 2].Shape);
			REQUIRE(middle != nullptr);
			CHECK(middle->From.y > 1.0f + NavigationDebugLift + 0.25f);
			// Then the polygons' edges.
			CHECK(commands[bakedArcLines + authoredLines].Color != NavigationDebugAuthoredLinkColor);
			// Without a mesh the authored arcs still show.
			scene.FindEntityByPath("/Navigation").Patch<NavigationComponent>([](NavigationComponent& navigation)
			{
				navigation.NavMesh.SetHandle(AssetHandle{});
			});
			DebugDrawList unbaked;
			CHECK(AppendNavigationDebugDraw(scene, setup.GetEditor().GetAssets(), unbaked) == authoredLines);
		}

		// The review of W51.1 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3H): a portal whose neighbouring tile the agent
		// type does not hold is drawn as a border, in the border colour; with that tile held, the shared edge is drawn once, from
		// the lower tile, in the interior colour.
		TEST_CASE("NavigationDebugDraw: a portal to a tile the mesh does not hold is drawn as a border")
		{
			Test::AutomationFixture setup("NavigationDebugDrawMissingTile");
			static_cast<void>(BakeArena(setup));
			const std::filesystem::path file = setup.GetEditorFixture().GetProjectRoot() / "Assets/Navigation/Scenes/Main.navmesh";
			// The mesh written over the scene's bake: the number of lines drawn, and the colours of those along x = 64 m.
			const auto draw = [&setup, &file](const NavMeshData& mesh)
			{
				REQUIRE(FileSystem::WriteFileAtomic(file, WriteNavMeshSource(mesh), {}).has_value());
				const Result<Json> reimported = setup.Call("asset.reimport", Json{ { "asset", "Assets/Navigation/Scenes/Main.navmesh" } });
				REQUIRE_MESSAGE(reimported.has_value(), reimported.error().ToString());
				DebugDrawList debug;
				const size_t lines = AppendNavigationDebugDraw(setup.GetEditor().GetScene(), setup.GetEditor().GetAssets(), debug);
				std::vector<glm::vec4> colors;
				for (const DebugDrawCommand& command : debug.GetCommands())
				{
					const DebugLine* line = std::get_if<DebugLine>(&command.Shape);
					REQUIRE(line != nullptr);
					if (line->From.x == 64.0f && line->To.x == 64.0f)
						colors.push_back(command.Color);
				}
				return std::pair(lines, colors);
			};
			// Tile (0, 0) alone: its +X portal faces no tile, so its four edges are borders.
			NavMeshData alone = Test::MakeGriddedTestMesh(0, 0, 2, true);
			alone.Agents[0].Tiles.pop_back();
			REQUIRE(ValidateNavMeshData(alone).has_value());
			const auto [aloneLines, aloneColors] = draw(alone);
			CHECK(aloneLines == 4);
			REQUIRE(aloneColors.size() == 1);
			CHECK(aloneColors[0] == GetNavigationDebugColor(0, true));
			// Both tiles: the portal once, from tile (0, 0), between polygons.
			const NavMeshData joined = Test::MakeGriddedTestMesh(0, 0, 2, true);
			REQUIRE(ValidateNavMeshData(joined).has_value());
			const auto [joinedLines, joinedColors] = draw(joined);
			CHECK(joinedLines == 7);
			REQUIRE(joinedColors.size() == 1);
			CHECK(joinedColors[0] == GetNavigationDebugColor(0, false));
		}

		// Skerries' S14 (ADR 0079 decision 1, item 1(b)): a world mesh has well over the list's 65,536 polygon edges, which,
		// drawn first, left no room for the links. The links come first, and the lines the list drops are logged once per
		// mesh for a host that keeps a NavigationDebugDrawLog (an editor viewport, every frame), at each call otherwise.
		TEST_CASE("NavigationDebugDraw: a mesh whose edges pass the list's cap still draws its links")
		{
			Test::AutomationFixture setup("NavigationDebugDrawCap");
			static_cast<void>(BakeArena(setup));
			Scene& scene = setup.GetEditor().GetScene();
			AssetManager& assets = setup.GetEditor().GetAssets();
			// Two tiles of 128 x 128 one-cell squares, 33,024 edges each, and a one-way link baked in the first.
			const std::string path = "Assets/Navigation/Scenes/Main.navmesh";
			REQUIRE(FileSystem::WriteFileAtomic(setup.GetEditorFixture().GetProjectRoot() / path, WriteNavMeshSource(Test::MakeLargeTestNavMesh()), {}).has_value());
			const Result<Json> reimported = setup.Call("asset.reimport", Json{ { "asset", path } });
			REQUIRE_MESSAGE(reimported.has_value(), reimported.error().ToString());
			const glm::vec3 authoredStart(10.0f, 0.0f, 10.0f);
			static_cast<void>(Test::AddNavLink(scene, "Authored", authoredStart, glm::vec3(12.0f, 1.0f, 10.0f), NavLinkComponent{}));

			constexpr size_t BakedLines = NavigationDebugArcSegments + 2;
			constexpr size_t AuthoredLines = NavigationDebugArcSegments;
			static_assert(Test::NavLargeMeshEdges > DebugDrawList::MaxCommands);
			constexpr size_t Lines = BakedLines + AuthoredLines + Test::NavLargeMeshEdges;
			constexpr size_t Dropped = Lines - DebugDrawList::MaxCommands;
			Test::ExpectLog named(LogLevel::Warn, path);
			Test::ExpectLog counted(LogLevel::Warn, std::to_string(Dropped));
			NavigationDebugDrawLog log;
			DebugDrawList debug;
			CHECK(AppendNavigationDebugDraw(scene, assets, debug, &log) == Lines);
			CHECK(debug.GetSize() == DebugDrawList::MaxCommands);
			CHECK(debug.GetDroppedCount() == Dropped);
			CHECK(named.GetMatchCount() == 1);
			CHECK(counted.GetMatchCount() == 1);
			// The links first: the baked arc in its agent type's colour, from its start, lifted; then the authored arc, white.
			const std::span<const DebugDrawCommand> commands = debug.GetCommands();
			const DebugLine* baked = std::get_if<DebugLine>(&commands[0].Shape);
			REQUIRE(baked != nullptr);
			CHECK(baked->From == Test::NavLargeMeshLinkStart + glm::vec3(0.0f, NavigationDebugLift, 0.0f));
			for (size_t index = 0; index < BakedLines; ++index)
				CHECK(commands[index].Color == GetNavigationDebugColor(0, true));
			const DebugLine* authored = std::get_if<DebugLine>(&commands[BakedLines].Shape);
			REQUIRE(authored != nullptr);
			CHECK(authored->From == authoredStart + glm::vec3(0.0f, NavigationDebugLift, 0.0f));
			for (size_t index = BakedLines; index < BakedLines + AuthoredLines; ++index)
				CHECK(commands[index].Color == NavigationDebugAuthoredLinkColor);
			CHECK(commands[BakedLines + AuthoredLines].Color != NavigationDebugAuthoredLinkColor);

			// The next frame of the same host logs nothing more; a call without a log (a capture) logs again.
			DebugDrawList next;
			CHECK(AppendNavigationDebugDraw(scene, assets, next, &log) == Lines);
			CHECK(next.GetDroppedCount() == Dropped);
			CHECK(named.GetMatchCount() == 1);
			// Another large mesh (the scene view showing another scene's): the same log warns again, once, and holds it.
			const Test::TempDirectory source("NavigationDebugDrawOther");
			const std::filesystem::path otherFile = source.GetPath() / "Other.navmesh";
			REQUIRE(FileSystem::WriteFileAtomic(otherFile, WriteNavMeshSource(Test::MakeLargeTestNavMesh()), {}).has_value());
			const Result<Json> imported = setup.Call("asset.import", Json{ { "source", otherFile.generic_string() }, { "destDir", "Assets/Navigation/Scenes" } });
			REQUIRE_MESSAGE(imported.has_value(), imported.error().ToString());
			const std::string otherPath = "Assets/Navigation/Scenes/Other.navmesh";
			const auto otherId = JsonReader((*imported)["asset"]["id"]).ReadUUID();
			REQUIRE(otherId);
			const AssetHandle otherHandle = *otherId;
			const AssetHandle meshHandle = scene.FindEntityByPath("/Navigation").GetComponent<NavigationComponent>().NavMesh.GetHandle();
			REQUIRE(otherHandle.IsValid());
			REQUIRE(otherHandle != meshHandle);
			scene.FindEntityByPath("/Navigation").Patch<NavigationComponent>([&otherHandle](NavigationComponent& navigation)
			{
				navigation.NavMesh.SetHandle(otherHandle);
			});
			Test::ExpectLog other(LogLevel::Warn, otherPath);
			for (int frame = 0; frame < 2; ++frame)
			{
				DebugDrawList switched;
				CHECK(AppendNavigationDebugDraw(scene, assets, switched, &log) == Lines);
				CHECK(switched.GetDroppedCount() == Dropped);
			}
			CHECK(other.GetMatchCount() == 1);
			CHECK(counted.GetMatchCount() == 2);
			CHECK(log.LoggedMesh == otherHandle);
			CHECK(named.GetMatchCount() == 1);
			scene.FindEntityByPath("/Navigation").Patch<NavigationComponent>([&meshHandle](NavigationComponent& navigation)
			{
				navigation.NavMesh.SetHandle(meshHandle);
			});
			DebugDrawList capture;
			CHECK(AppendNavigationDebugDraw(scene, assets, capture) == Lines);
			CHECK(named.GetMatchCount() == 2);
			CHECK(counted.GetMatchCount() == 3);
			// A list with room for every line drops none and logs nothing.
			NavigationDebugDrawLog quiet;
			scene.FindEntityByPath("/Navigation").Patch<NavigationComponent>([](NavigationComponent& navigation)
			{
				navigation.NavMesh.SetHandle(AssetHandle{});
			});
			DebugDrawList links;
			CHECK(AppendNavigationDebugDraw(scene, assets, links, &quiet) == AuthoredLines);
			CHECK(links.GetDroppedCount() == 0);
			CHECK_FALSE(quiet.LoggedMesh.has_value());
			CHECK(named.GetMatchCount() == 2);
		}

		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3H): after the authored links and before the polygon edges,
		// each agent's circle and velocity line and each obstacle's outline, in canonical order, with or without a mesh.
		TEST_CASE("NavigationDebugDraw: the navigation view draws each agent and obstacle after the links and before the polygon edges")
		{
			Test::AutomationFixture setup("NavigationDebugDrawCrowd");
			Scene& scene = setup.GetEditor().GetScene();
			static_cast<void>(Test::AddNavigationRidge(scene, { 0.0f, 64.0f, 128.0f }));
			static_cast<void>(Test::AddNavLink(scene, "Leap", glm::vec3(62.0f, 0.0f, 7.0f), glm::vec3(66.0f, 2.0f, 7.0f), NavLinkComponent{ .Kind = "Leap" }));
			const Result<Json> baked = setup.Call("navigation.bake", Json::object());
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			const auto place = [&scene](std::string_view name, const glm::vec3& position)
			{
				Entity entity = scene.CreateEntity(name);
				entity.Patch<TransformComponent>([&position](TransformComponent& transform)
				{
					transform.Translation = position;
				});
				return entity;
			};
			// A goat (its agent type's radius, 0.35 m), walking +X; a crab with its own radius; a heron of an agent type the mesh
			// lacks (the crowd's 0.5 m, as the crowd solves it: the W62.2 review, finding 2); a post and a buggy.
			place("Goat", glm::vec3(10.0f, 0.0f, 7.0f)).AddComponent<NavAgentComponent>(NavAgentComponent{ .AgentType = "Goat", .Velocity = glm::vec3(1.5f, 0.0f, 0.0f) });
			place("Crab", glm::vec3(12.0f, 0.0f, 7.0f)).AddComponent<NavAgentComponent>(NavAgentComponent{ .Radius = 0.25f });
			place("Heron", glm::vec3(13.0f, 0.0f, 7.0f)).AddComponent<NavAgentComponent>(NavAgentComponent{ .AgentType = "Heron" });
			place("Post", glm::vec3(14.0f, 1.0f, 7.0f)).AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Radius = 0.6f });
			place("Buggy", glm::vec3(16.0f, 0.5f, 7.0f)).AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Shape = NavObstacleShape::Box, .HalfExtents = glm::vec3(1.0f, 0.5f, 2.0f) });
			Entity hidden = place("Hidden", glm::vec3(18.0f, 0.0f, 7.0f));
			hidden.AddComponent<NavAgentComponent>();
			hidden.SetActive(false);

			const size_t crowdLines = 3 * (NavigationDebugCircleSegments + 1) + NavigationDebugCircleSegments + 4;
			DebugDrawList debug;
			const size_t lines = AppendNavigationDebugDraw(scene, setup.GetEditor().GetAssets(), debug);
			REQUIRE(debug.GetSize() == lines);
			const std::span<const DebugDrawCommand> commands = debug.GetCommands();
			// The baked arcs (Goat and Crab: two-way, 8 segments each) and the authored one come first.
			const size_t links = 3 * NavigationDebugArcSegments;
			REQUIRE(lines > links + crowdLines);
			CHECK(commands[links - 1].Color == NavigationDebugAuthoredLinkColor);
			// The goat's circle at its agent type's radius, from its +X point, then its velocity line over a second.
			const DebugLine* first = std::get_if<DebugLine>(&commands[links].Shape);
			REQUIRE(first != nullptr);
			CHECK(commands[links].Color == NavigationDebugAgentColor);
			CHECK(first->From.x == doctest::Approx(10.35f));
			CHECK(first->From.y == doctest::Approx(NavigationDebugLift));
			const DebugLine* velocity = std::get_if<DebugLine>(&commands[links + NavigationDebugCircleSegments].Shape);
			REQUIRE(velocity != nullptr);
			CHECK(velocity->To.x - velocity->From.x == doctest::Approx(1.5f));
			// The circle closes on itself.
			const DebugLine* last = std::get_if<DebugLine>(&commands[links + NavigationDebugCircleSegments - 1].Shape);
			REQUIRE(last != nullptr);
			CHECK(glm::length(last->To - first->From) < 1.0e-5f);
			// The crab's own radius; then the post (a circle) and the buggy (four lines) in the obstacle colour.
			const DebugLine* crab = std::get_if<DebugLine>(&commands[links + NavigationDebugCircleSegments + 1].Shape);
			REQUIRE(crab != nullptr);
			CHECK(crab->From.x == doctest::Approx(12.25f));
			const DebugLine* heron = std::get_if<DebugLine>(&commands[links + 2 * (NavigationDebugCircleSegments + 1)].Shape);
			REQUIRE(heron != nullptr);
			CHECK(heron->From.x == doctest::Approx(13.5f));
			CHECK(commands[links + 3 * (NavigationDebugCircleSegments + 1)].Color == NavigationDebugObstacleColor);
			CHECK(commands[links + crowdLines - 1].Color == NavigationDebugObstacleColor);
			// Then the polygon edges.
			CHECK(commands[links + crowdLines].Color != NavigationDebugObstacleColor);
			// Without a mesh the crowd still shows, after the authored arc.
			scene.FindEntityByPath("/Navigation").Patch<NavigationComponent>([](NavigationComponent& navigation)
			{
				navigation.NavMesh.SetHandle(AssetHandle{});
			});
			DebugDrawList unbaked;
			CHECK(AppendNavigationDebugDraw(scene, setup.GetEditor().GetAssets(), unbaked) == NavigationDebugArcSegments + crowdLines);
		}

		// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3G): after the crowd, each passage's baked box as its
		// twelve edges, then the polygon edges, a passage polygon's in its passage's state colour, as a link on a passage is;
		// the state is the scene's at the call (Open, and ClosedByObstacles under a Box NavObstacle), so a switch redraws only
		// the passage's lines.
		TEST_CASE("NavigationDebugDraw: a passage's polygons are drawn in its state's colour and its box outlined")
		{
			Test::AutomationFixture setup("NavigationDebugDrawPassages");
			Scene& scene = setup.GetEditor().GetScene();
			AssetManager& assets = setup.GetEditor().GetAssets();
			// A hall split at x = 0 by a wall whose doorway (z -1 to 1) holds the passage Door, and a ladder over the wall on a
			// closed passage of its own (Hatch, a box that holds no column's centre, so it marks only its link).
			static_cast<void>(Test::AddNavigationHall(scene, -6.0f, 6.0f));
			Test::AddNavigationWall(scene, "Wall", 0.0f, -1.0f, 1.0f);
			const glm::vec3 doorCenter(0.0f);
			const glm::vec3 doorHalfExtents(0.6f, 1.25f, 1.0f);
			Entity door = Test::AddNavPassage(scene, "Door", doorCenter, doorHalfExtents);
			Entity hatch = Test::AddNavLink(scene, "Hatch", glm::vec3(-2.0f, 0.0f, 4.0f), glm::vec3(2.0f, 0.0f, 4.0f), NavLinkComponent{ .Kind = "Ladder" });
			hatch.AddComponent<NavPassageComponent>(NavPassageComponent{ .HalfExtents = glm::vec3(0.01f, 1.0f, 0.01f), .Open = false, .Key = "Hatch" });
			const Result<Json> baked = setup.Call("navigation.bake", Json::object());
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			const AssetHandle handle = scene.FindEntityByPath("/Navigation").GetComponent<NavigationComponent>().NavMesh.GetHandle();
			const Result<AssetRef<Asset>> loaded = assets.Load(handle);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<NavMeshData> mesh = AssetCast<NavMeshData>(*loaded);
			REQUIRE(mesh != nullptr);
			REQUIRE(mesh->Passages.size() == 2);
			REQUIRE(mesh->Agents.size() == 1);
			size_t tileLinks = 0;
			for (const NavMeshTile& tile : mesh->Agents[0].Tiles)
				tileLinks += tile.Links.size();
			REQUIRE(tileLinks == 1);

			const size_t arcs = NavigationDebugArcSegments * 2; // the baked arc, then the authored one
			const auto boxColor = [&mesh, &door](const glm::vec4& doorColor, size_t entry)
			{
				return mesh->Passages[entry].Entity == door.GetUUID() ? doorColor : NavigationDebugPassageClosedColor;
			};
			const auto draw = [&scene, &assets](DebugDrawList& debug)
			{
				const size_t lines = AppendNavigationDebugDraw(scene, assets, debug);
				REQUIRE(debug.GetSize() == lines);
				return lines;
			};
			const auto lineOf = [](const DebugDrawList& debug, size_t index)
			{
				const DebugLine* line = std::get_if<DebugLine>(&debug.GetCommands()[index].Shape);
				REQUIRE(line != nullptr);
				return *line;
			};

			DebugDrawList open;
			const size_t lines = draw(open);
			REQUIRE(lines > arcs + 24);
			// The ladder's baked arc in its closed passage's colour; the authored arc stays white.
			CHECK(open.GetCommands()[0].Color == NavigationDebugPassageClosedColor);
			CHECK(open.GetCommands()[arcs - 1].Color == NavigationDebugAuthoredLinkColor);
			// The boxes in table order: twelve lines each, the quad at MinY from the first corner, lifted, in its state's colour.
			for (size_t entry = 0; entry < 2; ++entry)
			{
				const NavMeshPassage& passage = mesh->Passages[entry];
				const DebugLine first = lineOf(open, arcs + entry * 12);
				CHECK(first.From == glm::vec3(passage.Corners[0].x, passage.MinY + NavigationDebugLift, passage.Corners[0].y));
				CHECK(first.To == glm::vec3(passage.Corners[1].x, passage.MinY + NavigationDebugLift, passage.Corners[1].y));
				const DebugLine vertical = lineOf(open, arcs + entry * 12 + 11);
				CHECK(vertical.To == glm::vec3(passage.Corners[3].x, passage.MaxY + NavigationDebugLift, passage.Corners[3].y));
				for (size_t line = 0; line < 12; ++line)
					CHECK(open.GetCommands()[arcs + entry * 12 + line].Color == boxColor(NavigationDebugPassageOpenColor, entry));
			}
			// The polygon edges: the doorway's polygons' in the open colour, all inside its box (two cells' margin, as the bake's
			// case), none closed.
			size_t doorEdges = 0;
			for (size_t index = arcs + 24; index < lines; ++index)
			{
				const DebugDrawCommand& command = open.GetCommands()[index];
				CHECK(command.Color != NavigationDebugPassageClosedColor);
				if (command.Color != NavigationDebugPassageOpenColor)
					continue;
				++doorEdges;
				const DebugLine line = lineOf(open, index);
				CHECK(Test::IsInsideFootprint(line.From, doorCenter, doorHalfExtents, 0.4f));
				CHECK(Test::IsInsideFootprint(line.To, doorCenter, doorHalfExtents, 0.4f));
			}
			CHECK(doorEdges >= 4);

			// Closed: the same lines, the doorway's (its polygons' edges and its box) now in the closed colour.
			door.Patch<NavPassageComponent>([](NavPassageComponent& passage)
			{
				passage.Open = false;
			});
			DebugDrawList closed;
			REQUIRE(draw(closed) == lines);
			const auto expectSwitched = [&open, &lineOf, lines](const DebugDrawList& switched)
			{
				size_t moved = 0;
				for (size_t index = 0; index < lines; ++index)
				{
					const DebugDrawCommand& before = open.GetCommands()[index];
					const DebugDrawCommand& after = switched.GetCommands()[index];
					CHECK(lineOf(open, index).From == lineOf(switched, index).From);
					if (before.Color == NavigationDebugPassageOpenColor)
					{
						CHECK(after.Color == NavigationDebugPassageClosedColor);
						++moved;
					}
					else
					{
						CHECK(after.Color == before.Color);
					}
				}
				return moved;
			};
			CHECK(expectSwitched(closed) == doorEdges + 12);

			// Open, but ClosedByObstacles under a handcart's Box obstacle: closed; a Cylinder obstacle there leaves it open.
			door.Patch<NavPassageComponent>([](NavPassageComponent& passage)
			{
				passage.Open = true;
				passage.ClosedByObstacles = true;
			});
			Entity cart = scene.CreateEntity("Handcart");
			cart.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.5f, 0.0f);
			});
			cart.AddComponent<NavObstacleComponent>(NavObstacleComponent{ .Shape = NavObstacleShape::Cylinder, .Radius = 0.5f });
			DebugDrawList walker;
			REQUIRE(draw(walker) == lines + NavigationDebugCircleSegments);
			CHECK(walker.GetCommands()[arcs + NavigationDebugCircleSegments + (mesh->Passages[0].Entity == door.GetUUID() ? 0 : 12)].Color == NavigationDebugPassageOpenColor);
			cart.Patch<NavObstacleComponent>([](NavObstacleComponent& obstacle)
			{
				obstacle.Shape = NavObstacleShape::Box;
				obstacle.HalfExtents = glm::vec3(0.5f, 0.5f, 0.5f);
			});
			DebugDrawList blocked;
			REQUIRE(draw(blocked) == lines + 4);
			// Without the cart's four outline lines (after the authored arc), the lines are the closed door's.
			DebugDrawList withoutCart;
			for (size_t index = 0; index < blocked.GetSize(); ++index)
			{
				if (index < arcs || index >= arcs + 4)
				{
					const DebugLine line = lineOf(blocked, index);
					withoutCart.AddLine(line.From, line.To, blocked.GetCommands()[index].Color);
				}
			}
			CHECK(expectSwitched(withoutCart) == doorEdges + 12);
		}

		// The landing of phase 14 (ADR 0091's ledger, "Contended files": M68's one rebase covers M73's passage drawings where
		// they enter the snapshot, with no hunk in NavigationDebugDraw.*): with the Navigation flag, a snapshot whose render
		// origin is 15 km out holds the same passage boxes, polygons and links as at home, each once, less the origin.
		TEST_CASE("RenderAnnotations: a navigation passage's drawings enter a far snapshot's render space once")
		{
			Test::AutomationFixture setup("NavigationDebugDrawPassagesFar");
			Scene& scene = setup.GetEditor().GetScene();
			static_cast<void>(Test::AddNavigationHall(scene, -6.0f, 6.0f));
			Test::AddNavigationWall(scene, "Wall", 0.0f, -1.0f, 1.0f);
			static_cast<void>(Test::AddNavPassage(scene, "Door", glm::vec3(0.0f), glm::vec3(0.6f, 1.25f, 1.0f)));
			const Result<Json> baked = setup.Call("navigation.bake", Json::object());
			REQUIRE_MESSAGE(baked.has_value(), baked.error().ToString());
			TransformSystem::Update(scene);
			const auto makeView = [](const glm::dvec3& origin)
			{
				RenderSnapshot view;
				view.HasCamera = true;
				view.Origin = origin;
				view.Flags = RenderViewFlags::Navigation;
				return view;
			};
			const glm::dvec3 origin(15360.0, 0.0, 15104.0);
			RenderSnapshot home = makeView(glm::dvec3(0.0));
			REQUIRE(AppendRenderAnnotations(scene, setup.GetEditor().GetAssets(), PhysicsLayerTable(), nullptr, home).has_value());
			RenderSnapshot far = makeView(origin);
			REQUIRE(AppendRenderAnnotations(scene, setup.GetEditor().GetAssets(), PhysicsLayerTable(), nullptr, far).has_value());

			// The door's box (twelve edges) and the polygons, the door's in its open colour.
			REQUIRE(home.AnnotationDraw.GetSize() > 12);
			REQUIRE(far.AnnotationDraw.GetSize() == home.AnnotationDraw.GetSize());
			size_t passageLines = 0;
			for (size_t index = 0; index < home.AnnotationDraw.GetSize(); ++index)
			{
				CAPTURE(index);
				const DebugDrawCommand& world = home.AnnotationDraw.GetCommands()[index];
				const DebugDrawCommand& relative = far.AnnotationDraw.GetCommands()[index];
				CHECK(relative.Color == world.Color);
				const DebugLine* worldLine = std::get_if<DebugLine>(&world.Shape);
				const DebugLine* relativeLine = std::get_if<DebugLine>(&relative.Shape);
				REQUIRE(worldLine != nullptr);
				REQUIRE(relativeLine != nullptr);
				CHECK(relativeLine->From == glm::vec3(glm::dvec3(worldLine->From) - origin));
				CHECK(relativeLine->To == glm::vec3(glm::dvec3(worldLine->To) - origin));
				if (world.Color == NavigationDebugPassageOpenColor)
					++passageLines;
			}
			CHECK(passageLines >= 12);
		}
	}

}
