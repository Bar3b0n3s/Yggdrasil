#include "TestsPCH.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleSystem.h"
#include "Engine/Scene/Scene.h"
#include "Support/GoldenFarTwin.h"
#include "Support/GoldenImage.h"
#include "Support/GoldenScene.h"
#include "Support/HeadlessGpuFixture.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

// M59's goldens (Docs/Decisions/0080-m59-decals-and-trails.md decision 6; S10's checks), the two scenes of the golden scaffold
// Scaffold/GoldenDecals.jsonl (IdSeed 5602), each rendered through Test::RenderGoldenScene:
//   - Decals: a DecalSet's tyre tracks (Track.material: DecalTrack.png's treads and DecalTrackNormal.png) over a sand dune
//     Terrain and on up a Static mesh ramp, the oldest of a full ring fading by rank (RecycleFade); a Scorch decal
//     (emissive) round the corner of a wall, its far face turned 60 degrees from the projection fading by angle; a Moss
//     decal over the ground and a NoDecals statue standing in its box, which takes none; and a Mask-material footprint
//     cut at its AlphaCutoff. Edit scenes place no decals, so the test places the tracks with PlaceDecal, the
//     DecalSet:Place of a play session, at world time 0 (the golden view's SimulationTime) on the dune's and the ramp's
//     surfaces (GoldenSceneOptions::PrepareScene, which writes only the set's runtime ring).
//   - Trails: a Surface wake widening along its length behind a boat on M47's water, and an Additive Camera trail far off
//     in the fog. Edit scenes step no trails, so the test moves each trail's entity along its path for TrailTicks ticks of
//     FeatureTest's 64 Hz, as a lockstep session's transform update leaves it (its WorldTransform and the tick before's
//     PreviousWorldTransform, both runtime components, each with its precise translation, which M68's trails record from),
//     stepping the Particles phase's system each tick, and ends each path at the entity's authored pose. Both trails take
//     their keys by Length: the golden view extracts at SimulationTime 0, where every point's age is 0.
// Each test renders its scene twice to the same bytes, and once without its decals or trails to check that they changed
// the image.

namespace Engine {

	namespace {

		// FeatureTest's Simulation.FixedHz, and the ticks the trails record before the capture.
		constexpr float FeatureTestFixedDelta = 1.0f / 64.0f;
		constexpr uint64_t TrailTicks = 150;
		// The tracks: two wheels 1.8 m apart, TrackSteps prints each, 0.85 m apart along the path; the set's Capacity of 40
		// recycles the first 8.
		constexpr uint32_t TrackSteps = 24;
		constexpr float TrackGauge = 1.8f;
		constexpr float TrackSpacing = 0.85f;
		constexpr float TrackStart = -14.0f;

		// How many pixels of `a` and `b` differ by more than 4/255 in a colour channel.
		[[nodiscard]] size_t CountChangedPixels(const Image& a, const Image& b)
		{
			REQUIRE(a.Pixels.size() == b.Pixels.size());
			size_t changed = 0;
			for (size_t pixel = 0; pixel < a.Pixels.size() / 4; ++pixel)
			{
				int delta = 0;
				for (size_t channel = 0; channel < 3; ++channel)
				{
					const int left = std::to_integer<int>(a.Pixels[pixel * 4 + channel]);
					const int right = std::to_integer<int>(b.Pixels[pixel * 4 + channel]);
					delta = std::max(delta, left > right ? left - right : right - left);
				}
				changed += delta > 4 ? 1U : 0U;
			}
			return changed;
		}

		// The golden scene `name` rendered as every golden is.
		[[nodiscard]] Image CaptureScene(Test::HeadlessGpuFixture& gpu, std::string_view name, const Test::GoldenSceneOptions& options)
		{
			const Result<Image> image = Test::RenderGoldenScene(gpu, name, options);
			REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
			REQUIRE(image->IsValid());
			CHECK(image->Width == 640);
			CHECK(image->Height == 360);
			return *image;
		}

		[[nodiscard]] Entity FindEntity(Scene& scene, std::string_view path)
		{
			Result<Entity> entity = scene.ResolveEntityPath(path);
			REQUIRE_MESSAGE(entity.has_value(), entity.error().ToString());
			return *entity;
		}

		// A surface point and its normal under the world point (x, z).
		struct SurfacePoint
		{
			float Height = 0.0f;
			glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
		};

		// The tracks' surfaces: the Ramp's top face where (x, z) lies over it, else the Dune's terrain; (x, z) and the result in
		// the reference's frame of `frame` (home's at home; M68's far twins, Support/GoldenFarTwin.h).
		[[nodiscard]] SurfacePoint SampleTrackSurface(Scene& scene, const HeightfieldData& heightfield, float x, float z, const Test::FarTwinFrame& frame)
		{
			// The ramp is the unit cube scaled: its top face is local y = 0.5 over [-0.5, 0.5] in x and z.
			const Entity ramp = FindEntity(scene, "/Ramp");
			const glm::mat4 rampWorld = frame.ToReference(ramp.GetComponent<WorldTransformComponent>().Matrix);
			const glm::vec3 up = glm::normalize(glm::vec3(rampWorld[1]));
			const glm::vec3 top = glm::vec3(rampWorld * glm::vec4(0.0f, 0.5f, 0.0f, 1.0f));
			const float height = top.y - (up.x * (x - top.x) + up.z * (z - top.z)) / up.y;
			const glm::vec3 onTop = glm::vec3(glm::inverse(rampWorld) * glm::vec4(x, height, z, 1.0f));
			if (std::abs(onTop.x) <= 0.5f && std::abs(onTop.z) <= 0.5f)
				return { .Height = height, .Normal = up };

			const Entity dune = FindEntity(scene, "/Dune");
			const TerrainComponent& terrain = dune.GetComponent<TerrainComponent>();
			const TerrainExtent extent{ .Size = terrain.Size, .HeightScale = terrain.HeightScale };
			const glm::vec3 origin = glm::vec3(frame.ToReference(dune.GetComponent<WorldTransformComponent>().Matrix)[3]);
			const glm::vec2 localXZ(x - origin.x, z - origin.z);
			const std::optional<float> terrainHeight = SampleTerrainHeight(heightfield, extent, localXZ);
			const std::optional<glm::vec3> normal = SampleTerrainNormal(heightfield, extent, localXZ);
			REQUIRE(terrainHeight.has_value());
			REQUIRE(normal.has_value());
			return { .Height = origin.y + *terrainHeight, .Normal = *normal };
		}

		// Places the Tracks set's prints at world time 0: left and right wheels along a gentle curve from the dune's far side
		// over its crest and up the ramp toward the camera, each print turned onto its surface and along the path.
		[[nodiscard]] Status PlaceTracksInFrame(Scene& scene, AssetManager& assets, const Test::FarTwinFrame& frame)
		{
			const Entity dune = FindEntity(scene, "/Dune");
			Result<AssetRef<Asset>> loaded = assets.Load(dune.GetComponent<TerrainComponent>().Heightfield.GetHandle());
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			const AssetRef<HeightfieldData> heightfield = AssetCast<HeightfieldData>(*loaded);
			REQUIRE(heightfield);
			const Entity tracks = FindEntity(scene, "/Tracks");
			for (uint32_t step = 0; step < TrackSteps; ++step)
			{
				const float z = TrackStart + TrackSpacing * static_cast<float>(step);
				const float centre = 3.5f + 1.2f * std::sin(z * 0.15f);
				const glm::vec3 along = glm::normalize(glm::vec3(0.18f * std::cos(z * 0.15f), 0.0f, 1.0f));
				const glm::vec3 across = glm::normalize(glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), along));
				const float heading = std::atan2(along.x, along.z);
				for (const float side : { -0.5f, 0.5f })
				{
					const glm::vec3 wheel = glm::vec3(centre, 0.0f, z) + across * (side * TrackGauge);
					const SurfacePoint surface = SampleTrackSurface(scene, *heightfield, wheel.x, wheel.z, frame);
					const glm::quat onSurface = glm::rotation(glm::vec3(0.0f, 1.0f, 0.0f), glm::normalize(surface.Normal));
					const DecalPlacement placement{ .Position = frame.Place(glm::vec3(wheel.x, surface.Height, wheel.z)),
						.Rotation = onSurface * glm::angleAxis(heading, glm::vec3(0.0f, 1.0f, 0.0f)),
						.Size = glm::vec3(0.7f, 2.0f, 0.95f) };
					const Result<uint64_t> serial = PlaceDecal(tracks, placement, 0.0);
					REQUIRE_MESSAGE(serial.has_value(), serial.error().ToString());
				}
			}
			return {};
		}

		// The tracks placed at home.
		[[nodiscard]] Status PlaceTracks(Scene& scene, AssetManager& assets)
		{
			return PlaceTracksInFrame(scene, assets, {});
		}

		// Puts `entity` at `position` this tick and `previous` the tick before, keeping its authored rotation and scale, as a
		// lockstep session's transform update leaves it: its WorldTransform and the tick before's PreviousWorldTransform, each
		// with its precise translation (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3A), which a root's
		// float translation is exactly and which the trail system records from.
		void PoseTrail(Entity entity, const glm::mat4& authored, const glm::vec3& position, const glm::vec3& previous)
		{
			glm::mat4 world = authored;
			world[3] = glm::vec4(position, 1.0f);
			glm::mat4 before = authored;
			before[3] = glm::vec4(previous, 1.0f);
			WorldTransformComponent& current = entity.GetComponent<WorldTransformComponent>();
			current.Matrix = world;
			current.Translation = glm::dvec3(position);
			if (!entity.HasComponent<PreviousWorldTransformComponent>())
				entity.AddComponent<PreviousWorldTransformComponent>();
			PreviousWorldTransformComponent& last = entity.GetComponent<PreviousWorldTransformComponent>();
			last.Matrix = before;
			last.Translation = glm::dvec3(previous);
		}

		// The Wake's position `ticks` before the last: back along the boat's course (toward -Z, curving to its left), so the
		// boat sails 6.5 m/s toward the camera's right.
		[[nodiscard]] glm::vec3 WakePosition(const glm::vec3& end, uint64_t ticks)
		{
			const float distance = 6.5f * FeatureTestFixedDelta * static_cast<float>(ticks);
			const glm::vec3 course = glm::normalize(glm::vec3(0.34f, 0.0f, 1.0f));
			const glm::vec3 left = glm::vec3(-course.z, 0.0f, course.x);
			return end - course * distance + left * (1.4f * (1.0f - std::cos(distance * 0.18f)));
		}

		// The Gull's position `ticks` before the last: an arc in the air, climbing and falling once.
		[[nodiscard]] glm::vec3 GullPosition(const glm::vec3& end, uint64_t ticks)
		{
			const float angle = 2.2f * FeatureTestFixedDelta * static_cast<float>(ticks);
			return end + glm::vec3(4.0f * (std::cos(angle) - 1.0f), 1.2f * std::sin(2.0f * angle), -4.0f * std::sin(angle));
		}

		// Steps the Wake and the Gull for TrailTicks ticks, as a lockstep session's Particles phase does, each tick's pose on
		// its path, the last its authored one.
		// Each path computed in the reference's frame of `frame` and placed in its own (M68's far twins, Support/GoldenFarTwin.h;
		// home's at home).
		[[nodiscard]] Status RunTrailsInFrame(Scene& scene, const Test::FarTwinFrame& frame)
		{
			Entity wake = FindEntity(scene, "/Wake");
			Entity gull = FindEntity(scene, "/Gull");
			const glm::mat4 wakeWorld = frame.ToReference(wake.GetComponent<WorldTransformComponent>().Matrix);
			const glm::mat4 gullWorld = frame.ToReference(gull.GetComponent<WorldTransformComponent>().Matrix);
			const glm::vec3 wakeEnd(wakeWorld[3]);
			const glm::vec3 gullEnd(gullWorld[3]);
			ParticleSystem particles(FeatureTestFixedDelta);
			for (uint64_t tick = 1; tick <= TrailTicks; ++tick)
			{
				const uint64_t left = TrailTicks - tick;
				PoseTrail(wake, wakeWorld, frame.Place(WakePosition(wakeEnd, left)), frame.Place(WakePosition(wakeEnd, left + 1)));
				PoseTrail(gull, gullWorld, frame.Place(GullPosition(gullEnd, left)), frame.Place(GullPosition(gullEnd, left + 1)));
				particles.Step(scene, tick);
			}
			// Held at their authored poses, as a session that stopped there leaves them.
			PoseTrail(wake, wakeWorld, frame.Place(wakeEnd), frame.Place(wakeEnd));
			PoseTrail(gull, gullWorld, frame.Place(gullEnd), frame.Place(gullEnd));
			return {};
		}

		// The trails run at home.
		[[nodiscard]] Status RunTrails(Scene& scene, AssetManager& /*assets*/)
		{
			return RunTrailsInFrame(scene, {});
		}

	}

	TEST_SUITE(Test::GoldenSuite)
	{
		// The tracks, the scorch, the moss and the footprint draw; the statue in the moss's box takes none; and a render without
		// the snapshot's decals differs clearly from them.
		TEST_CASE("Golden: Decals")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const auto inspect = [](const RenderSnapshot& snapshot)
			{
				// The three authored decals and the ring's newest 40 placements (its oldest at opacity 0, by RecycleFade's rank).
				CHECK(snapshot.Decals.size() == 43);
				const size_t tracks = static_cast<size_t>(std::ranges::count_if(snapshot.Decals, [](const DecalItem& decal)
				{
					return decal.Serial != 0;
				}));
				CHECK(tracks == 40);
				// The statue's figure is the one mesh item that receives no decal.
				const size_t refusing = static_cast<size_t>(std::ranges::count_if(snapshot.Meshes, [](const MeshDrawItem& mesh)
				{
					return !mesh.ReceiveDecals;
				}));
				CHECK(refusing == 1);
				REQUIRE(snapshot.Terrains.size() == 1);
				CHECK(snapshot.Terrains.front().ReceiveDecals);
			};
			const Test::GoldenSceneOptions options{ .PrepareScene = &PlaceTracks, .InspectSnapshot = inspect };
			const Image decals = CaptureScene(gpu, "Decals", options);
			const Image plain = CaptureScene(gpu, "Decals", { .PrepareScene = &PlaceTracks, .EditSnapshot = [](RenderSnapshot& snapshot)
			{
				snapshot.Decals.clear();
			} });
			const size_t changed = CountChangedPixels(decals, plain);
			CAPTURE(changed);
			CHECK(changed > 4000);
			CHECK(CaptureScene(gpu, "Decals", { .PrepareScene = &PlaceTracks }).Pixels == decals.Pixels);
			ENGINE_CHECK_GOLDEN("Decals", decals, gpu.GetDevice().GetInfo().DeviceClass);
			// The far twin at the map's corner (M68, decision 3M), its tracks placed in its frame.
			Test::CheckCornerTwinInFrames(gpu, "Decals", [](const Test::FarTwinFrame& frame)
			{
				return Test::GoldenSceneOptions{ .PrepareScene = [frame](Scene& scene, AssetManager& assets)
				{
					return PlaceTracksInFrame(scene, assets, frame);
				} };
			});
		}

		// The wake and the gull's trail draw; a render without the snapshot's trails differs clearly from them.
		TEST_CASE("Golden: Trails")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			const auto inspect = [](const RenderSnapshot& snapshot)
			{
				REQUIRE(snapshot.Trails.size() == 2);
				CHECK(snapshot.Trails[0].Alignment != snapshot.Trails[1].Alignment);
				CHECK(snapshot.Trails[0].Blend != snapshot.Trails[1].Blend);
				for (const TrailItem& trail : snapshot.Trails)
				{
					CAPTURE(trail.Entity);
					CHECK(trail.Count > 20);
				}
			};
			const Image trails = CaptureScene(gpu, "Trails", { .PrepareScene = &RunTrails, .InspectSnapshot = inspect });
			const Image plain = CaptureScene(gpu, "Trails", { .PrepareScene = &RunTrails, .EditSnapshot = [](RenderSnapshot& snapshot)
			{
				snapshot.Trails.clear();
				snapshot.TrailPoints.clear();
			} });
			const size_t changed = CountChangedPixels(trails, plain);
			CAPTURE(changed);
			CHECK(changed > 2000);
			CHECK(CaptureScene(gpu, "Trails", { .PrepareScene = &RunTrails }).Pixels == trails.Pixels);
			ENGINE_CHECK_GOLDEN("Trails", trails, gpu.GetDevice().GetInfo().DeviceClass);
			// The far twin at the map's corner (M68, decision 3M), its paths placed in its frame.
			Test::CheckCornerTwinInFrames(gpu, "Trails", [](const Test::FarTwinFrame& frame)
			{
				return Test::GoldenSceneOptions{ .PrepareScene = [frame](Scene& scene, AssetManager& /*assets*/)
				{
					return RunTrailsInFrame(scene, frame);
				} };
			});
		}
	}

}
