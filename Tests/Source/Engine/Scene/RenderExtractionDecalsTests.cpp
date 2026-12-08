#include "TestsPCH.h"

#include "Engine/Scene/RenderExtraction.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/TrailStateComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <string>
#include <string_view>
#include <vector>

// The decals' and trails' extraction (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3D), beside
// RenderExtractionTests.cpp, which is at MSVC's section limit.

namespace Engine {

	namespace {

		constexpr AssetHandle Scorch{ 0xdec1 };
		constexpr AssetHandle Track{ 0xdec2 };

		Entity CreateAt(Scene& scene, std::string_view name, const glm::vec3& at)
		{
			Entity entity = scene.CreateEntity(std::string(name));
			entity.Patch<TransformComponent>([&at](TransformComponent& transform)
			{
				transform.Translation = at;
			});
			return entity;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("RenderExtraction: a Decal and a DecalSet's live placements become decal items in canonical order with their fades")
		{
			Test::SceneTestFixture setup;
			Scene& scene = setup.GetScene();
			{
				const Result<RenderSnapshot> none = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8 });
				REQUIRE(none.has_value());
				CHECK(none->Decals.empty());
			}
			Entity tracks = CreateAt(scene, "Tracks", glm::vec3(0.0f));
			tracks.AddComponent<DecalSetComponent>(DecalSetComponent{ .Material = TypedAssetHandle<AssetType::Material>(Track),
				.Capacity = 8,
				.Opacity = 0.5f,
				.Lifetime = 10.0f,
				.FadeInTime = 2.0f,
				.FadeOutTime = 0.0f,
				.SortOrder = 4,
				.AffectNormal = false });
			Entity scorch = CreateAt(scene, "Scorch", glm::vec3(1.0f, 2.0f, 3.0f));
			scorch.AddComponent<DecalComponent>(DecalComponent{ .Material = TypedAssetHandle<AssetType::Material>(Scorch),
				.Size = glm::vec3(2.0f, 0.5f, 4.0f),
				.Opacity = 0.75f,
				.AngleFadeStart = 10.0f,
				.AngleFadeEnd = 20.0f,
				.FadeDistanceStart = 30.0f,
				.FadeDistanceEnd = 40.0f,
				.SortOrder = -3,
				.AffectEmissive = false });
			CreateAt(scene, "Blank", glm::vec3(0.0f)).AddComponent<DecalComponent>();
			Entity hidden = CreateAt(scene, "Hidden", glm::vec3(0.0f));
			hidden.AddComponent<DecalComponent>(DecalComponent{ .Material = TypedAssetHandle<AssetType::Material>(Scorch) });
			hidden.SetActive(false);
			const glm::quat turned = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			REQUIRE(PlaceDecal(tracks, DecalPlacement{ .Position = glm::vec3(5.0f, 0.0f, 0.0f) }, 0.0).has_value());
			REQUIRE(PlaceDecal(tracks, DecalPlacement{ .Position = glm::vec3(6.0f, 0.0f, 0.0f), .Rotation = turned, .Size = glm::vec3(1.0f, 2.0f, 3.0f) }, 9.0)
					.has_value());
			REQUIRE(PlaceDecal(tracks, DecalPlacement{ .Position = glm::vec3(7.0f, 0.0f, 0.0f), .Opacity = 0.5f }, 10.0).has_value());
			TransformSystem::Update(scene);

			// At 11 s the first placement (age 11) is dead, the second (age 2) faded in, the third (age 1) half way.
			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8, .SimulationTime = 11.0 });
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			REQUIRE(snapshot->Decals.size() == 3);
			// The Decals first, then the sets' placements, each in canonical order.
			const DecalItem& decal = snapshot->Decals[0];
			CHECK(decal.Entity == scorch.GetUUID());
			CHECK(decal.Material == Scorch);
			CHECK(decal.World == glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f)), glm::vec3(2.0f, 0.5f, 4.0f)));
			CHECK(decal.Opacity == 0.75f);
			CHECK(decal.AngleFadeStart == 10.0f);
			CHECK(decal.AngleFadeEnd == 20.0f);
			CHECK(decal.FadeDistanceStart == 30.0f);
			CHECK(decal.FadeDistanceEnd == 40.0f);
			CHECK(decal.SortOrder == -3);
			CHECK(decal.Affect == static_cast<uint32_t>(DecalAffect::BaseColor | DecalAffect::Normal | DecalAffect::Roughness));
			CHECK(decal.Serial == 0);
			const DecalItem& second = snapshot->Decals[1];
			CHECK(second.Entity == tracks.GetUUID());
			CHECK(second.Material == Track);
			CHECK(second.Serial == 2);
			CHECK(second.Opacity == doctest::Approx(0.5));
			CHECK(second.SortOrder == 4);
			CHECK(second.Affect == static_cast<uint32_t>(DecalAffect::BaseColor | DecalAffect::Roughness | DecalAffect::Emissive));
			// The placement's box: its position, its (normalized) rotation and its size.
			const glm::quat placed = tracks.GetComponent<DecalSetStateComponent>().Ring[1].Rotation;
			CHECK(glm::abs(glm::dot(placed, turned)) == doctest::Approx(1.0));
			CHECK(second.World == glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(6.0f, 0.0f, 0.0f)) * glm::mat4_cast(placed), glm::vec3(1.0f, 2.0f, 3.0f)));
			const DecalItem& third = snapshot->Decals[2];
			CHECK(third.Serial == 3);
			CHECK(third.Opacity == doctest::Approx(0.125));
			// A view at time 0 sees every placement at age 0 (none dead, each not yet faded in).
			const Result<RenderSnapshot> early = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8, .SimulationTime = 0.0 });
			REQUIRE(early.has_value());
			REQUIRE(early->Decals.size() == 4);
			CHECK(early->Decals[1].Opacity == 0.0f);
		}

		TEST_CASE("RenderExtraction: an entity tagged NoDecals and its subtree give meshes, terrains and scatter that receive no decal")
		{
			Test::SceneTestFixture setup;
			Scene& scene = setup.GetScene();
			const auto addReceivers = [&scene](Entity parent)
			{
				Entity mesh = scene.CreateEntity("Mesh");
				REQUIRE(scene.SetParent(mesh, parent, std::nullopt, false));
				mesh.AddComponent<MeshRendererComponent>().Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
				Entity ground = scene.CreateEntity("Ground");
				REQUIRE(scene.SetParent(ground, parent, std::nullopt, false));
				ground.AddComponent<TerrainComponent>(TerrainComponent{ .Heightfield = TypedAssetHandle<AssetType::Heightfield>(AssetHandle(0x4f1)) });
				FoliageComponent foliage;
				foliage.Instances = TypedAssetHandle<AssetType::Foliage>(AssetHandle(0xf01));
				ground.AddComponent<FoliageComponent>(foliage);
			};
			Entity statue = scene.CreateEntity("Statue");
			statue.AddTag(NoDecalsTag);
			addReceivers(statue);
			addReceivers(scene.CreateEntity("Plaza"));
			TransformSystem::Update(scene);

			// Without a decal in the scene, no receiver is resolved: everything receives.
			const auto extract = [&scene]()
			{
				Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8 });
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				REQUIRE(snapshot->Meshes.size() == 2);
				REQUIRE(snapshot->Terrains.size() == 2);
				REQUIRE(snapshot->Foliage.size() == 2);
				return std::move(*snapshot);
			};
			{
				const RenderSnapshot snapshot = extract();
				for (int index = 0; index < 2; ++index)
				{
					CHECK(snapshot.Meshes[index].ReceiveDecals);
					CHECK(snapshot.Terrains[index].ReceiveDecals);
					CHECK(snapshot.Foliage[index].ReceiveDecals);
				}
			}
			scene.CreateEntity("Scorch").AddComponent<DecalSetComponent>();
			{
				// The tagged statue's subtree first (canonical order), then the plaza's.
				const RenderSnapshot snapshot = extract();
				CHECK_FALSE(snapshot.Meshes[0].ReceiveDecals);
				CHECK_FALSE(snapshot.Terrains[0].ReceiveDecals);
				CHECK_FALSE(snapshot.Foliage[0].ReceiveDecals);
				CHECK(snapshot.Meshes[1].ReceiveDecals);
				CHECK(snapshot.Terrains[1].ReceiveDecals);
				CHECK(snapshot.Foliage[1].ReceiveDecals);
			}
			statue.RemoveTag(NoDecalsTag);
			{
				const RenderSnapshot snapshot = extract();
				CHECK(snapshot.Meshes[0].ReceiveDecals);
				CHECK(snapshot.Terrains[0].ReceiveDecals);
				CHECK(snapshot.Foliage[0].ReceiveDecals);
			}
		}

		TEST_CASE("RenderExtraction: a trail's points take their widths and colours by age or by length, with a head at the rendered pose")
		{
			Test::SceneTestFixture setup;
			Scene& scene = setup.GetScene();
			const auto addTrail = [&scene](std::string_view name, TrailCurveAxis axis)
			{
				Entity entity = CreateAt(scene, name, glm::vec3(4.0f, 0.0f, 0.0f));
				TrailComponent trail{ .Lifetime = 4.0f, .Width = 2.0f, .Color = glm::vec4(1.0f, 0.5f, 0.25f, 1.0f), .CurveAxis = axis, .Intensity = 2.0f };
				trail.WidthKeys = { ParticleSizeKey{ .Time = 0.0f, .Size = 1.0f }, ParticleSizeKey{ .Time = 1.0f, .Size = 0.0f } };
				trail.TextureMode = TrailTextureMode::Tile;
				trail.TileLength = 3.0f;
				trail.Alignment = TrailAlignment::Surface;
				trail.SurfaceNormal = glm::vec3(0.0f, 2.0f, 0.0f);
				trail.Blend = ParticleBlend::Additive;
				entity.AddComponent<TrailComponent>(trail);
				// Points at x = 0 (time 0) and x = 3 (time 3), oldest first; the head at the entity's x = 4.
				TrailStateComponent state;
				state.Points = { TrailPoint{ .Position = glm::vec3(0.0f), .Tick = 0, .Time = 0.0 },
					TrailPoint{ .Position = glm::vec3(3.0f, 0.0f, 0.0f), .Tick = 3, .Time = 3.0 } };
				state.LastTick = 3;
				entity.AddComponent<TrailStateComponent>(state);
				return entity;
			};
			Entity byAge = addTrail("ByAge", TrailCurveAxis::Age);
			Entity byLength = addTrail("ByLength", TrailCurveAxis::Length);
			Entity idle = addTrail("Idle", TrailCurveAxis::Age);
			idle.Patch<TrailComponent>([](TrailComponent& trail)
			{
				trail.Emitting = false;
			});
			CreateAt(scene, "Empty", glm::vec3(0.0f)).AddComponent<TrailComponent>();
			TransformSystem::Update(scene);

			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8, .SimulationTime = 4.0 });
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			REQUIRE(snapshot->Trails.size() == 3);
			const TrailItem& age = snapshot->Trails[0];
			CHECK(age.Entity == byAge.GetUUID());
			CHECK(age.First == 0);
			REQUIRE(age.Count == 3);
			CHECK(age.Blend == RenderParticleBlend::Additive);
			CHECK(age.Alignment == RenderTrailAlignment::Surface);
			CHECK(age.SurfaceNormal == glm::vec3(0.0f, 1.0f, 0.0f));
			CHECK(age.TextureMode == RenderTrailTextureMode::Tile);
			CHECK(age.TileLength == 3.0f);
			// Head first: the head (age 0, at the entity), then x = 3 (age 1 of 4), then x = 0 (age 4 of 4).
			const TrailPointItem* points = &snapshot->TrailPoints[age.First];
			CHECK(points[0].Position == glm::vec3(4.0f, 0.0f, 0.0f));
			CHECK(points[1].Position == glm::vec3(3.0f, 0.0f, 0.0f));
			CHECK(points[2].Position == glm::vec3(0.0f));
			CHECK(points[0].Distance == 0.0f);
			CHECK(points[1].Distance == 1.0f);
			CHECK(points[2].Distance == 4.0f);
			CHECK(points[0].Width == 2.0f);
			CHECK(points[1].Width == doctest::Approx(1.5));
			CHECK(points[2].Width == 0.0f);
			CHECK(points[0].Color == glm::vec4(2.0f, 1.0f, 0.5f, 1.0f));
			// By length: the head 0, x = 3 at 1 of 4 m, x = 0 at the tail.
			const TrailItem& length = snapshot->Trails[1];
			CHECK(length.Entity == byLength.GetUUID());
			REQUIRE(length.Count == 3);
			CHECK(snapshot->TrailPoints[length.First + 1].Width == doctest::Approx(1.5));
			CHECK(snapshot->TrailPoints[length.First + 2].Width == 0.0f);
			// Not Emitting: its points without a head.
			const TrailItem& still = snapshot->Trails[2];
			CHECK(still.Entity == idle.GetUUID());
			REQUIRE(still.Count == 2);
			CHECK(snapshot->TrailPoints[still.First].Position == glm::vec3(3.0f, 0.0f, 0.0f));
			// The W59.1 review's finding 1: at an alpha below 1 the head lies between the poses of the trails' last two ticks, so
			// a drawn head is followed by the points before the last tick (3): the head, then x = 0; a trail without a head keeps
			// every point.
			const Result<RenderSnapshot> between = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8, .Alpha = 0.5f, .SimulationTime = 3.5 });
			REQUIRE_MESSAGE(between.has_value(), between.error().ToString());
			REQUIRE(between->Trails.size() == 3);
			REQUIRE(between->Trails[0].Count == 2);
			CHECK(between->TrailPoints[between->Trails[0].First].Position == glm::vec3(4.0f, 0.0f, 0.0f));
			CHECK(between->TrailPoints[between->Trails[0].First + 1].Position == glm::vec3(0.0f));
			CHECK(between->TrailPoints[between->Trails[0].First + 1].Distance == 4.0f);
			CHECK(between->Trails[2].Count == 2);
			// An edit scene (no trail state) extracts no trail.
			idle.RemoveComponent<TrailStateComponent>();
			byAge.RemoveComponent<TrailStateComponent>();
			byLength.RemoveComponent<TrailStateComponent>();
			const Result<RenderSnapshot> none = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8 });
			REQUIRE(none.has_value());
			CHECK(none->Trails.empty());
			CHECK(none->TrailPoints.empty());
		}
	}

}
