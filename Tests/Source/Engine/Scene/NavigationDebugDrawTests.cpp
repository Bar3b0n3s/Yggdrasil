#include "TestsPCH.h"
#include "Engine/Scene/NavigationDebugDraw.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavigationComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderAnnotations.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/AutomationTestClient.h"
#include "Support/NavigationTestScene.h"

#include <doctest/doctest.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <utility>
#include <variant>
#include <vector>

// The navigation view (Scene/NavigationDebugDraw.h; Docs/Decisions/0045-m30-navigation.md decision 12): the baked mesh's
// polygon edges, and their way into a view through RenderViewFlags::Navigation and AppendRenderAnnotations.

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

		// M51 (Docs/Decisions/0070-m51-tiled-navigation.md decision 3H): after the polygons (each tile's, a portal once), each
		// baked link as an arc of 8 segments in its agent type's colour (two more lines of an arrowhead when one-way), then each
		// authored NavLink as a white arc, so a link the bake left out still shows.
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
			// The last lines are the authored arcs, white; the first of them starts at Leap's entity, lifted.
			const std::span<const DebugDrawCommand> commands = debug.GetCommands();
			const DebugLine* authored = std::get_if<DebugLine>(&commands[lines - authoredLines].Shape);
			REQUIRE(authored != nullptr);
			CHECK(commands[lines - authoredLines].Color == NavigationDebugAuthoredLinkColor);
			CHECK(authored->From == glm::vec3(62.0f, NavigationDebugLift, 7.0f));
			// The arc rises above the line between its ends at its middle.
			const DebugLine* middle = std::get_if<DebugLine>(&commands[lines - authoredLines + NavigationDebugArcSegments / 2].Shape);
			REQUIRE(middle != nullptr);
			CHECK(middle->From.y > 1.0f + NavigationDebugLift + 0.25f);
			// The baked arcs are in their agent type's colour.
			const DebugDrawCommand& firstBaked = commands[polygonLines];
			CHECK(glm::vec3(firstBaked.Color) == glm::vec3(GetNavigationDebugColor(0, true)));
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
	}

}
