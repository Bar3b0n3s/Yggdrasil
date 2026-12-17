#include "TestsPCH.h"
#include "Engine/Scene/RopeExtraction.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/BuiltinMeshes.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshDeform.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/PassBindingCache.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/SkinningPass.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/DisabledTag.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/RopeRendererComponent.h"
#include "Engine/Scene/Components/RopeStateComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsRopes.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/BufferReadback.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <numbers>
#include <cstring>
#include <functional>
#include <limits>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

// The ropes' drawing (M70, Docs/Decisions/0094-m70-ropes.md decision 3J): a rope's tube item, its rings placed by its joint
// palette, in play (its two ticks' cables resampled by arc length and blended, meeting its rendered ends; a winch's insertion)
// and in an edit scene (its catenary), and its drawn width; and on the GPU, through the existing deform path (the Deform stage's
// Skinning pass over the built-in RopeTube), a 5 mm rope 100 m off covering a pixel along its whole span at 1080p, and the
// deformed tube equal to the CPU reference's. Its own file: RenderExtractionTests.cpp is at MSVC's section limit.

namespace Engine {

	namespace {

		constexpr double LastRing = static_cast<double>(RopeTubeRings - 1);

		// The test's own arc-length resampling of `points` to RopeTubeRings points, independent of ResampleRopeCable's.
		std::vector<glm::dvec3> ResampleByArc(const std::vector<glm::dvec3>& points)
		{
			double total = 0.0;
			for (size_t index = 1; index < points.size(); ++index)
				total += glm::length(points[index] - points[index - 1]);
			std::vector<glm::dvec3> rings;
			for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
			{
				double remaining = total * static_cast<double>(ring) / LastRing;
				size_t index = 0;
				while (index + 2 < points.size() && remaining > glm::length(points[index + 1] - points[index]))
				{
					remaining -= glm::length(points[index + 1] - points[index]);
					++index;
				}
				const double span = glm::length(points[index + 1] - points[index]);
				rings.push_back(points[index] + (points[index + 1] - points[index]) * (span > 0.0 ? std::min(remaining / span, 1.0) : 0.0));
			}
			return rings;
		}

		std::vector<glm::dvec3> ToWorld(const glm::dvec3& anchor, const std::vector<glm::vec3>& points)
		{
			std::vector<glm::dvec3> world;
			for (const glm::vec3& point : points)
				world.push_back(anchor + glm::dvec3(point));
			return world;
		}

		double ArcLength(const std::vector<glm::dvec3>& points)
		{
			double total = 0.0;
			for (size_t index = 1; index < points.size(); ++index)
				total += glm::length(points[index] - points[index - 1]);
			return total;
		}

		double GetRingHeight(uint32_t ring)
		{
			return static_cast<double>(ring) / LastRing - 0.5;
		}

		// The world position the item's palette gives the RopeTube's point (x, ring height, z) of ring `ring`.
		glm::dvec3 PlaceRingPoint(const MeshDrawItem& item, uint32_t ring, float x, float z)
		{
			const glm::vec4 local = item.JointPalette[ring] * glm::vec4(x, static_cast<float>(GetRingHeight(ring)), z, 1.0f);
			return glm::dvec3(glm::vec3(item.World[3])) + glm::dvec3(glm::vec3(local));
		}

		std::vector<glm::dvec3> GetRingCentres(const MeshDrawItem& item)
		{
			std::vector<glm::dvec3> centres;
			for (uint32_t ring = 0; ring < item.JointPalette.size(); ++ring)
				centres.push_back(PlaceRingPoint(item, ring, 0.0f, 0.0f));
			return centres;
		}

		const MeshDrawItem* FindRopeItem(const RenderSnapshot& snapshot, UUID entity)
		{
			const auto found = std::find_if(snapshot.Meshes.begin(), snapshot.Meshes.end(), [entity](const MeshDrawItem& item)
			{
				return item.Entity == entity && item.Mesh == BuiltinAssetHandles::RopeTubeMesh;
			});
			return found != snapshot.Meshes.end() ? &*found : nullptr;
		}

		// The rope item of `entity` in `scene`'s snapshot at `alpha`, its rings' centres.
		std::vector<glm::dvec3> ExtractRingCentres(const Scene& scene, UUID entity, float alpha)
		{
			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Alpha = alpha });
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			const MeshDrawItem* item = FindRopeItem(*snapshot, entity);
			REQUIRE(item != nullptr);
			REQUIRE(item->JointPalette.size() == RopeTubeRings);
			return GetRingCentres(*item);
		}

		glm::dvec3 GetRenderedPoint(ConstEntity entity, float alpha, const glm::vec3& anchor)
		{
			return glm::dvec3(glm::vec3(ComputeRenderedWorldMatrix(entity, alpha) * glm::vec4(anchor, 1.0f)));
		}

		constexpr AssetHandle GlowMaterial(0x70a0000000000101);

		// An edit scene with a primary camera at the origin looking down -Z (Clear black) and one rope of RopeRenderer
		// `renderer` from (-span / 2, height, -distance) to the world point (span / 2, height, -distance), its Length `length`.
		Entity AddRopeScene(Scene& scene, float span, float height, float distance, float length, float radius, const RopeRendererComponent& renderer)
		{
			scene.CreateEntity("Camera").AddComponent<CameraComponent>(CameraComponent{ .FarClip = 1000.0f, .Primary = true, .Clear = ClearMode::Color, .ClearColor = glm::vec3(0.0f) });
			Entity rope = scene.CreateEntity("Rope");
			rope.Patch<TransformComponent>([span, height, distance](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-0.5f * span, height, -distance);
			});
			rope.AddComponent<RopeComponent>(RopeComponent{ .ConnectedAnchor = glm::vec3(0.5f * span, height, -distance), .Length = length, .MaxLength = 1000.0f, .Radius = radius });
			rope.AddComponent<RopeRendererComponent>(renderer);
			TransformSystem::Update(scene);
			return rope;
		}

		int GetPixelSum(const Image& image, uint32_t x, uint32_t y)
		{
			const std::span<const std::byte> row = image.GetRow(y);
			int sum = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				sum += std::to_integer<int>(row[static_cast<size_t>(x) * 4 + channel]);
			return sum;
		}

		// The columns strictly between the projected ends of the rope `item` (3 pixels in from each) and how many of them hold
		// a pixel brighter than the black clear within 2 rows of the rope's projected centre line.
		struct RopeColumnCoverage
		{
			uint32_t Columns = 0;
			uint32_t Covered = 0;
		};

		RopeColumnCoverage MeasureRopeCoverage(const Image& image, const RenderSnapshot& snapshot, const MeshDrawItem& item)
		{
			const glm::mat4 viewProjection = snapshot.Camera.Projection * snapshot.Camera.View;
			std::vector<glm::vec2> line;
			for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
			{
				const float height = static_cast<float>(ring) / static_cast<float>(RopeTubeRings - 1) - 0.5f;
				const glm::vec4 world = item.World * item.JointPalette[ring] * glm::vec4(0.0f, height, 0.0f, 1.0f);
				const glm::vec4 clip = viewProjection * world;
				line.emplace_back((clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(image.Width), (0.5f - clip.y / clip.w * 0.5f) * static_cast<float>(image.Height));
			}
			RopeColumnCoverage coverage;
			const auto first = static_cast<uint32_t>(std::ceil(line.front().x)) + 3;
			const auto last = static_cast<uint32_t>(std::floor(line.back().x)) - 3;
			for (uint32_t x = first; x <= last; ++x)
			{
				const float centre = static_cast<float>(x) + 0.5f;
				size_t segment = 0;
				while (segment + 2 < line.size() && line[segment + 1].x < centre)
					++segment;
				const float fraction = std::clamp((centre - line[segment].x) / (line[segment + 1].x - line[segment].x), 0.0f, 1.0f);
				const auto row = static_cast<int>(std::floor(line[segment].y + (line[segment + 1].y - line[segment].y) * fraction));
				bool covered = false;
				for (int y = std::max(row - 2, 0); y <= std::min(row + 2, static_cast<int>(image.Height) - 1); ++y)
					covered = covered || GetPixelSum(image, x, static_cast<uint32_t>(y)) > 60;
				++coverage.Columns;
				coverage.Covered += covered ? 1u : 0u;
			}
			return coverage;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("RopeExtraction: a rope's rings are its two ticks' cables resampled by arc length and blended at the snapshot's alpha, meeting its rendered ends")
		{
			// In play: a load swinging under a kinematic hoist. Each ring is its two ticks' cables (the RopeStateComponent's),
			// each resampled by arc length, blended at the alpha, plus each end's difference from its rendered point spread
			// along the arc; ring 0 is the hoist's rendered anchor, the last ring the load's.
			{
				Test::SceneTestFixture play;
				Scene& playScene = play.GetScene();
				static_cast<void>(Test::AddGround(playScene));
				Entity hoist = Test::AddBoxBody(playScene, "Hoist", glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
				Entity hung = Test::AddBoxBody(playScene, "Hung", glm::vec3(3.0f, 9.25f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
				hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = hung.GetUUID(),
					.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
					.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
					.Length = 10.0f });
				hoist.AddComponent<RopeRendererComponent>();
				Result<Scope<PlaySession>> started = Test::StartPhysicsSession(play, Test::MakePhysicsSessionSpecification(play));
				REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
				PlaySession& session = **started;
				Test::RunTicks(session, 45);
				const Scene& scene = session.GetScene();
				const ConstEntity hoistEntity = scene.FindEntityByPath("/Hoist");
				const ConstEntity hungEntity = scene.FindEntityByPath("/Hung");
				const RopeStateComponent& state = hoistEntity.GetComponent<RopeStateComponent>();
				REQUIRE(state.Points.size() == state.PreviousPoints.size());
				const std::vector<glm::dvec3> to = ResampleByArc(ToWorld(state.CableAnchor, state.Points));
				const std::vector<glm::dvec3> from = ResampleByArc(ToWorld(state.CableAnchor, state.PreviousPoints));
				double moved = 0.0;
				for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
					moved = std::max(moved, glm::length(to[ring] - from[ring]));
				CHECK(moved > 1.0e-3); // the cable swings
				for (const float alpha : { 0.0f, 0.25f, 0.5f, 1.0f })
				{
					CAPTURE(alpha);
					const std::vector<glm::dvec3> centres = ExtractRingCentres(scene, hoistEntity.GetUUID(), alpha);
					const glm::dvec3 start = GetRenderedPoint(hoistEntity, alpha, state.StartAnchor);
					const glm::dvec3 end = GetRenderedPoint(hungEntity, alpha, state.EndAnchor);
					const glm::dvec3 startDifference = start - (from.front() + (to.front() - from.front()) * static_cast<double>(alpha));
					const glm::dvec3 endDifference = end - (from.back() + (to.back() - from.back()) * static_cast<double>(alpha));
					CHECK(glm::length(centres.front() - start) < 1.0e-4);
					CHECK(glm::length(centres.back() - end) < 1.0e-4);
					for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
					{
						CAPTURE(ring);
						const double along = static_cast<double>(ring) / LastRing;
						const glm::dvec3 expected = from[ring] + (to[ring] - from[ring]) * static_cast<double>(alpha) + startDifference * (1.0 - along) + endDifference * along;
						CHECK(glm::length(centres[ring] - expected) < 1.0e-4);
					}
				}
			}

			// By hand: uneven points (an even split by point would not follow the arc), a previous cable elsewhere, and both ends'
			// rendered points away from the cable's: the hoist's anchor 0.2 m sideways, the load's 0.38 m. The hoist's own mesh
			// item comes first, and the tube shares its PickId.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hoist = scene.CreateEntity("Hoist");
			hoist.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.2f, 20.5f, 0.0f);
			});
			hoist.AddComponent<MeshRendererComponent>().Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
			Entity load = scene.CreateEntity("Load");
			load.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(4.5f, 9.75f, 1.0f);
				transform.Rotation = glm::angleAxis(0.5f, glm::vec3(0.0f, 0.0f, 1.0f));
			});
			hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = load.GetUUID(), .Anchor = glm::vec3(0.0f, -0.5f, 0.0f), .Radius = 0.02f });
			RopeRendererComponent& renderer = hoist.AddComponent<RopeRendererComponent>(RopeRendererComponent{ .CastShadows = false, .ReceiveShadows = true });
			renderer.Material.SetHandle(AssetHandle(0x70a0000000000001));
			RopeStateComponent& state = hoist.AddComponent<RopeStateComponent>();
			state.CableAnchor = glm::dvec3(0.0, 20.0, 0.0);
			state.Points = { glm::vec3(0.0f), glm::vec3(0.1f, -0.2f, 0.0f), glm::vec3(0.4f, -0.5f, 0.1f), glm::vec3(2.0f, -6.0f, 0.5f), glm::vec3(4.0f, -10.0f, 1.0f) };
			state.PreviousPoints = { glm::vec3(0.0f), glm::vec3(0.0f, -3.0f, 0.0f), glm::vec3(1.0f, -6.0f, 0.0f), glm::vec3(2.0f, -8.0f, 0.2f), glm::vec3(3.0f, -10.0f, 0.5f) };
			state.StartBody = hoist.GetUUID();
			state.StartAnchor = glm::vec3(0.0f, -0.5f, 0.0f);
			state.EndAttached = true;
			state.EndBody = load.GetUUID();
			state.EndAnchor = glm::vec3(0.0f, 0.25f, 0.0f);
			TransformSystem::Update(scene);
			const std::vector<glm::dvec3> to = ResampleByArc(ToWorld(state.CableAnchor, state.Points));
			const std::vector<glm::dvec3> from = ResampleByArc(ToWorld(state.CableAnchor, state.PreviousPoints));
			const glm::dvec3 start = GetRenderedPoint(hoist, 1.0f, state.StartAnchor);
			const glm::dvec3 end = GetRenderedPoint(load, 1.0f, state.EndAnchor);
			CHECK(glm::length(end - to.back()) > 0.25); // the load's rendered anchor is away from the cable's end
			for (const float alpha : { 0.0f, 0.5f, 1.0f })
			{
				CAPTURE(alpha);
				const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Alpha = alpha });
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				REQUIRE(snapshot->Meshes.size() == 2);
				CHECK(snapshot->Meshes[0].Mesh == BuiltinAssetHandles::CubeMesh);
				const MeshDrawItem& item = snapshot->Meshes[1];
				CHECK(item.Mesh == BuiltinAssetHandles::RopeTubeMesh);
				CHECK(item.Entity == hoist.GetUUID());
				CHECK(item.PickId == snapshot->Meshes[0].PickId);
				REQUIRE(item.PickId >= 1);
				CHECK(snapshot->PickTable[item.PickId - 1] == hoist.GetUUID());
				CHECK(item.Materials == std::vector<AssetHandle>{ AssetHandle(0x70a0000000000001) });
				CHECK_FALSE(item.CastShadows);
				CHECK(item.ReceiveShadows);
				CHECK(glm::vec3(item.World[3]) == glm::vec3(start));
				REQUIRE(item.JointPalette.size() == RopeTubeRings);
				const std::vector<glm::dvec3> centres = GetRingCentres(item);
				const glm::dvec3 startDifference = start - (from.front() + (to.front() - from.front()) * static_cast<double>(alpha));
				const glm::dvec3 endDifference = end - (from.back() + (to.back() - from.back()) * static_cast<double>(alpha));
				CHECK(glm::length(centres.front() - start) < 1.0e-5);
				CHECK(glm::length(centres.back() - end) < 1.0e-5);
				for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
				{
					CAPTURE(ring);
					const double along = static_cast<double>(ring) / LastRing;
					const glm::dvec3 expected = from[ring] + (to[ring] - from[ring]) * static_cast<double>(alpha) + startDifference * (1.0 - along) + endDifference * along;
					CHECK(glm::length(centres[ring] - expected) < 1.0e-5);
				}
			}

			// A free end adds no difference at the end: the last ring is the cable's own end.
			hoist.Patch<RopeStateComponent>([](RopeStateComponent& free)
			{
				free.EndAttached = false;
				free.EndBody = UUID();
			});
			const std::vector<glm::dvec3> hanging = ExtractRingCentres(scene, hoist.GetUUID(), 1.0f);
			CHECK(glm::length(hanging.back() - to.back()) < 1.0e-5);
			CHECK(glm::length(hanging.front() - start) < 1.0e-5);

			// A cable with a point that is not finite, or of fewer than two points, draws nothing (the hoist's mesh item stays).
			hoist.Patch<RopeStateComponent>([](RopeStateComponent& lost)
			{
				lost.Points[2].y = std::numeric_limits<float>::quiet_NaN();
			});
			const Result<RenderSnapshot> unfinite = ExtractRenderSnapshot(scene, {});
			REQUIRE_MESSAGE(unfinite.has_value(), unfinite.error().ToString());
			CHECK(unfinite->Meshes.size() == 1);
			CHECK(FindRopeItem(*unfinite, hoist.GetUUID()) == nullptr);
			hoist.Patch<RopeStateComponent>([](RopeStateComponent& lost)
			{
				lost.Points.resize(1);
				lost.PreviousPoints.resize(1);
			});
			const Result<RenderSnapshot> single = ExtractRenderSnapshot(scene, {});
			REQUIRE_MESSAGE(single.has_value(), single.error().ToString());
			CHECK(single->Meshes.size() == 1);
			CHECK(FindRopeItem(*single, hoist.GetUUID()) == nullptr);
		}

		TEST_CASE("RopeExtraction: a winch's inserted point moves no ring by more than its arc-length share")
		{
			// A load paid out from a kinematic hoist at 1 m/s: each split of the cable's first link inserts a point into both of its
			// ticks' cables. From the frame drawn at the end of one tick (alpha 1) to the first of the next (alpha 0), whose cable
			// before the step is the last tick's with the inserted point, each ring moves by at most its share of the drawn arc's
			// change (ring j its j / 255), plus 0.1 mm: rings follow the arc, not the point indices, which an insertion shifts by one.
			Test::SceneTestFixture play;
			Scene& playScene = play.GetScene();
			Entity hoist = Test::AddBoxBody(playScene, "Hoist", glm::vec3(0.0f, 30.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
			Entity hung = Test::AddBoxBody(playScene, "Hung", glm::vec3(0.0f, 24.25f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = hung.GetUUID(),
				.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
				.Length = 5.0f,
				.MaxLength = 20.0f,
				.WinchSpeed = 1.0f,
				.MassPerMetre = 0.5f });
			hoist.AddComponent<RopeRendererComponent>();
			Result<Scope<PlaySession>> started = Test::StartPhysicsSession(play, Test::MakePhysicsSessionSpecification(play));
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			Test::RunTicks(session, 2);
			const UUID hoistId = session.GetScene().FindEntityByPath("/Hoist").GetUUID();
			uint32_t insertions = 0;
			for (uint32_t tick = 0; tick < 150; ++tick)
			{
				CAPTURE(tick);
				const Scene& scene = session.GetScene();
				const size_t before = scene.FindEntityByID(hoistId).GetComponent<RopeStateComponent>().Points.size();
				const std::vector<glm::dvec3> last = ExtractRingCentres(scene, hoistId, 1.0f);
				Test::RunTicks(session, 1);
				const size_t after = scene.FindEntityByID(hoistId).GetComponent<RopeStateComponent>().Points.size();
				if (after > before)
					++insertions;
				const std::vector<glm::dvec3> next = ExtractRingCentres(scene, hoistId, 0.0f);
				const double share = std::abs(ArcLength(next) - ArcLength(last));
				for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
				{
					CAPTURE(ring);
					CHECK(glm::length(next[ring] - last[ring]) <= share * static_cast<double>(ring) / LastRing + 1.0e-4);
				}
			}
			CHECK(insertions >= 3);
			CHECK(session.GetScene().FindEntityByID(hoistId).GetComponent<RopeComponent>().Length > 6.5f);
		}

		TEST_CASE("RopeExtraction: a cable swinging through its frame's old flip angle turns its tube less than 30 degrees a tick")
		{
			// The W70.4 render review's finding 1. Ring 0's normal was the world axis least aligned with ring 0's tangent, taken
			// afresh each frame, so the whole tube turned a quarter turn about the cable whenever two of that tangent's components
			// passed each other. A kinematic hoist circling 1.5 m round once in 3 s swings its 10 m load round under it, its cable's
			// start tangent passing abs(x) = abs(z) again and again: from one tick's frame (alpha 1) to the next, ring 0's normal
			// turns less than 30 degrees, carried from step to step in the RopeStateComponent.
			Test::SceneTestFixture play;
			Scene& playScene = play.GetScene();
			Entity hoist = Test::AddBoxBody(playScene, "Hoist", glm::vec3(1.5f, 20.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
			Entity hung = Test::AddBoxBody(playScene, "Hung", glm::vec3(1.5f, 9.25f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = hung.GetUUID(),
				.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
				.Length = 10.0f });
			hoist.AddComponent<RopeRendererComponent>();
			Result<Scope<PlaySession>> started = Test::StartPhysicsSession(play, Test::MakePhysicsSessionSpecification(play));
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			const UUID hoistId = session.GetScene().FindEntityByPath("/Hoist").GetUUID();
			double leastDot = 1.0;
			uint32_t ties = 0;
			std::optional<glm::dvec3> last;
			std::optional<bool> xWider;
			for (uint32_t tick = 0; tick < 360; ++tick)
			{
				CAPTURE(tick);
				const double turn = 2.0 * std::numbers::pi * static_cast<double>(tick + 1) / 180.0;
				session.GetScene().FindEntityByID(hoistId).Patch<TransformComponent>([turn](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(static_cast<float>(1.5 * DetMath::Cos(turn)), 20.0f, static_cast<float>(1.5 * DetMath::Sin(turn)));
				});
				Test::RunTicks(session, 1);
				const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(session.GetScene(), { .Alpha = 1.0f });
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				const MeshDrawItem* item = FindRopeItem(*snapshot, hoistId);
				REQUIRE(item != nullptr);
				const glm::dvec3 normal = glm::normalize(glm::dvec3(glm::vec3(item->JointPalette[0][0])));
				const glm::dvec3 tangent = glm::normalize(glm::dvec3(glm::vec3(item->JointPalette[0][1])));
				const bool wider = std::abs(tangent.x) > std::abs(tangent.z);
				if (xWider.has_value() && *xWider != wider)
					++ties;
				xWider = wider;
				if (last.has_value())
					leastDot = std::min(leastDot, glm::dot(*last, normal));
				last = normal;
			}
			CAPTURE(ties);
			CAPTURE(leastDot);
			CHECK(ties >= 4);
			CHECK(leastDot > 0.8660254); // cos 30 degrees
		}

		TEST_CASE("RopeExtraction: an edit scene draws a rope as its catenary")
		{
			// A 10 m rope between two posts 8 m apart sags as its catenary (MakePhysicsRopeRestCable): the rings run along it,
			// evenly spaced by arc, from the first post's anchor to the second's, each turned along the cable. A rope not attached
			// hangs straight down its Length; a rope without a RopeRenderer, or disabled, draws no tube.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity first = scene.CreateEntity("First");
			first.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 10.0f, 0.0f);
			});
			Entity second = scene.CreateEntity("Second");
			second.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(8.0f, 10.0f, 0.0f);
			});
			first.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = second.GetUUID(), .Anchor = glm::vec3(0.0f, -0.5f, 0.0f), .ConnectedAnchor = glm::vec3(0.0f, -0.5f, 0.0f) });
			first.AddComponent<RopeRendererComponent>();
			Entity free = scene.CreateEntity("Free");
			free.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-5.0f, 12.0f, 0.0f);
			});
			free.AddComponent<RopeComponent>(RopeComponent{ .Attached = false, .Length = 6.0f });
			free.AddComponent<RopeRendererComponent>();
			Entity bare = scene.CreateEntity("Bare");
			bare.AddComponent<RopeComponent>();
			Entity disabled = scene.CreateEntity("Disabled");
			disabled.AddComponent<RopeComponent>();
			disabled.AddComponent<RopeRendererComponent>();
			disabled.AddComponent<DisabledTag>();
			TransformSystem::Update(scene);

			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, {});
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			CHECK(snapshot->Meshes.size() == 2);
			CHECK(FindRopeItem(*snapshot, bare.GetUUID()) == nullptr);
			CHECK(FindRopeItem(*snapshot, disabled.GetUUID()) == nullptr);
			const MeshDrawItem* item = FindRopeItem(*snapshot, first.GetUUID());
			REQUIRE(item != nullptr);
			REQUIRE(item->JointPalette.size() == RopeTubeRings);
			const std::vector<glm::dvec3> centres = GetRingCentres(*item);
			const RopeComponent& rope = first.GetComponent<RopeComponent>();
			const glm::dvec3 start(0.0, 9.5, 0.0);
			const glm::dvec3 end(8.0, 9.5, 0.0);
			const std::vector<glm::dvec3> catenary = MakePhysicsRopeRestCable(rope, start, end);
			REQUIRE(catenary.size() >= 3);
			const std::vector<glm::dvec3> expected = ResampleByArc(catenary);
			CHECK(glm::length(centres.front() - start) < 1.0e-5);
			CHECK(glm::length(centres.back() - end) < 1.0e-5);
			const double spacing = ArcLength(catenary) / LastRing;
			CHECK(ArcLength(catenary) == doctest::Approx(10.0).epsilon(0.01));
			double lowest = start.y;
			for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
			{
				CAPTURE(ring);
				CHECK(glm::length(centres[ring] - expected[ring]) < 1.0e-5);
				lowest = std::min(lowest, centres[ring].y);
				if (ring > 0)
					CHECK(glm::length(centres[ring] - centres[ring - 1]) == doctest::Approx(spacing).epsilon(0.02));
				// The ring's plane is across the cable: its tangent column along the neighbours' difference, the other two
				// columns across it, of one length.
				const glm::dvec3 tangent(glm::vec3(item->JointPalette[ring][1]));
				const glm::dvec3 across = centres[std::min<uint32_t>(ring + 1, RopeTubeRings - 1)] - centres[ring > 0 ? ring - 1 : 0];
				CHECK(glm::dot(tangent, glm::normalize(across)) > 0.9999);
				const glm::dvec3 normal(glm::vec3(item->JointPalette[ring][0]));
				const glm::dvec3 binormal(glm::vec3(item->JointPalette[ring][2]));
				CHECK(std::abs(glm::dot(normal, tangent)) < 1.0e-6);
				CHECK(std::abs(glm::dot(binormal, tangent)) < 1.0e-6);
				CHECK(std::abs(glm::dot(normal, binormal)) < 1.0e-6);
				CHECK(glm::length(normal) == doctest::Approx(glm::length(binormal)));
				CHECK(glm::dot(glm::cross(normal, tangent), binormal) > 0.0); // a rotation, never a mirror
			}
			CHECK(lowest < start.y - 2.0); // it sags

			const MeshDrawItem* hanging = FindRopeItem(*snapshot, free.GetUUID());
			REQUIRE(hanging != nullptr);
			const std::vector<glm::dvec3> straight = GetRingCentres(*hanging);
			for (uint32_t ring = 0; ring < RopeTubeRings; ++ring)
			{
				CAPTURE(ring);
				CHECK(glm::length(straight[ring] - glm::dvec3(-5.0, 12.0 - 6.0 * static_cast<double>(ring) / LastRing, 0.0)) < 1.0e-5);
			}
		}

		TEST_CASE("RopeExtraction: a rope keeps MinScreenWidth at any distance and its Radius where that is wider")
		{
			// A 5 mm rope across a 1080p view at 10, 100 and 1,000 m spans MinScreenWidth 1.5 pixels at every ring (its radius
			// grows with the ring's distance from the camera); a 0.5 m rope keeps its Radius where that is wider; an orthographic
			// view's MinScreenWidth is the same at any distance; without a camera the tube has its Radius. The ring's radius is
			// uniform in its plane.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity camera = scene.CreateEntity("Camera");
			camera.AddComponent<CameraComponent>(CameraComponent{ .FarClip = 5000.0f, .Primary = true });
			std::vector<Entity> ropes;
			for (const float distance : { 10.0f, 100.0f, 1000.0f })
			{
				Entity rope = scene.CreateEntity("Rope");
				rope.Patch<TransformComponent>([distance](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(-0.3f * distance, 0.1f * distance, -distance);
				});
				rope.AddComponent<RopeComponent>(RopeComponent{ .ConnectedAnchor = glm::vec3(0.3f * distance, -0.1f * distance, -distance),
					.Length = 0.5f * distance,
					.MaxLength = 1000.0f });
				rope.AddComponent<RopeRendererComponent>();
				ropes.push_back(rope);
			}
			Entity wide = scene.CreateEntity("Wide");
			wide.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(-3.0f, -2.0f, -10.0f);
			});
			wide.AddComponent<RopeComponent>(RopeComponent{ .ConnectedAnchor = glm::vec3(3.0f, -2.0f, -10.0f), .Length = 6.0f, .Radius = 0.5f });
			wide.AddComponent<RopeRendererComponent>();
			TransformSystem::Update(scene);

			const auto checkRadii = [&](const RenderSnapshot& snapshot, ConstEntity entity, const std::function<double(const glm::dvec3&)>& expected)
			{
				const MeshDrawItem* item = FindRopeItem(snapshot, entity.GetUUID());
				REQUIRE(item != nullptr);
				REQUIRE(item->JointPalette.size() == RopeTubeRings);
				for (uint32_t ring = 0; ring < RopeTubeRings; ring += 15)
				{
					CAPTURE(ring);
					const glm::dvec3 centre = PlaceRingPoint(*item, ring, 0.0f, 0.0f);
					const double radius = expected(centre);
					CHECK(glm::length(PlaceRingPoint(*item, ring, 0.5f, 0.0f) - centre) == doctest::Approx(radius).epsilon(1.0e-4));
					CHECK(glm::length(PlaceRingPoint(*item, ring, 0.0f, 0.5f) - centre) == doctest::Approx(radius).epsilon(1.0e-4));
					CHECK(glm::length(PlaceRingPoint(*item, ring, 0.35355339f, 0.35355339f) - centre) == doctest::Approx(radius).epsilon(1.0e-4));
				}
			};

			const Result<RenderSnapshot> perspective = ExtractRenderSnapshot(scene, { .Width = 1920, .Height = 1080 });
			REQUIRE_MESSAGE(perspective.has_value(), perspective.error().ToString());
			REQUIRE(perspective->HasCamera);
			const double focal = std::abs(static_cast<double>(perspective->Camera.Projection[1][1]));
			CHECK(focal == doctest::Approx(1.0 / std::tan(glm::radians(30.0))).epsilon(1.0e-5));
			// The width in pixels of a diameter at a distance: 2 r f H / (2 d).
			const auto pixels = [focal](double radius, double distance)
			{
				return radius * focal * 1080.0 / distance;
			};
			for (const Entity& rope : ropes)
			{
				checkRadii(*perspective, rope, [&](const glm::dvec3& centre)
				{
					const double radius = 1.5 * glm::length(centre) / (focal * 1080.0);
					CHECK(radius > 0.005);
					CHECK(pixels(radius, glm::length(centre)) == doctest::Approx(1.5).epsilon(1.0e-6));
					return radius;
				});
			}
			checkRadii(*perspective, wide, [&](const glm::dvec3& centre)
			{
				CHECK(pixels(0.5, glm::length(centre)) > 1.5);
				return 0.5;
			});

			camera.Patch<CameraComponent>([](CameraComponent& component)
			{
				component.Projection = ProjectionType::Orthographic;
				component.OrthographicSize = 600.0f;
			});
			const Result<RenderSnapshot> orthographic = ExtractRenderSnapshot(scene, { .Width = 1920, .Height = 1080 });
			REQUIRE_MESSAGE(orthographic.has_value(), orthographic.error().ToString());
			for (const Entity& rope : ropes)
			{
				checkRadii(*orthographic, rope, [](const glm::dvec3&)
				{
					return 1.5 * 600.0 / 1080.0;
				});
			}

			camera.RemoveComponent<CameraComponent>();
			const Result<RenderSnapshot> unseen = ExtractRenderSnapshot(scene, { .Width = 1920, .Height = 1080 });
			REQUIRE_MESSAGE(unseen.has_value(), unseen.error().ToString());
			REQUIRE_FALSE(unseen->HasCamera);
			for (const Entity& rope : ropes)
			{
				checkRadii(*unseen, rope, [](const glm::dvec3&)
				{
					return 0.005;
				});
			}
			CHECK(ComputeRopeDrawnRadius(0.005f, 0.0f, &perspective->Camera, glm::dvec3(0.0, 0.0, -1000.0)) == 0.005f);
		}

		// M68's render space at the landing (Docs/Decisions/0094-m70-ropes.md decision 3J's form; Docs/Decisions/
		// 0092-m68-camera-relative-rendering.md decision 3D): the same scene at home and with every root moved by M68's corner
		// rig offset (24,576 m on X and Z, 34.75 km out, a multiple of RenderOriginGrid, every translation exact there), the
		// rope in force's cable anchor moved alike: a primary camera, a hoist whose rope in force (its RopeStateComponent) holds a
		// turned load, and a rope at rest between two posts, its catenary drawn, with MinScreenWidth widening both. The far
		// snapshot renders at the far origin, and each rope's item is the home item's bits: its World, small, and its palette.
		TEST_CASE("RopeExtraction: a rope far from the world origin draws in render space as at home")
		{
			const glm::dvec3 offset(24576.0, 0.0, 24576.0);
			struct Ropes
			{
				UUID Hoist{};
				UUID Line{};
			};
			const auto build = [&offset](Scene& scene, bool far) -> Ropes
			{
				const glm::vec3 shift = far ? glm::vec3(offset) : glm::vec3(0.0f);
				const auto place = [&scene, &shift](std::string_view name, const glm::vec3& translation, const glm::quat& rotation)
				{
					Entity entity = scene.CreateEntity(name);
					entity.Patch<TransformComponent>([&shift, &translation, &rotation](TransformComponent& transform)
					{
						transform.Translation = translation + shift;
						transform.Rotation = rotation;
					});
					return entity;
				};
				const glm::quat level(1.0f, 0.0f, 0.0f, 0.0f);
				place("Camera", glm::vec3(0.0f, 10.0f, 30.0f), level).AddComponent<CameraComponent>(CameraComponent{ .FarClip = 1000.0f, .Primary = true });
				Entity hoist = place("Hoist", glm::vec3(0.25f, 20.5f, 0.0f), level);
				Entity load = place("Load", glm::vec3(4.5f, 9.75f, 1.0f), glm::angleAxis(0.5f, glm::vec3(0.0f, 0.0f, 1.0f)));
				hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = load.GetUUID(), .Anchor = glm::vec3(0.0f, -0.5f, 0.0f), .Radius = 0.02f });
				hoist.AddComponent<RopeRendererComponent>(RopeRendererComponent{ .MinScreenWidth = 4.0f });
				RopeStateComponent& state = hoist.AddComponent<RopeStateComponent>();
				state.CableAnchor = far ? offset : glm::dvec3(0.0);
				state.Points = { glm::vec3(0.25f, 20.0f, 0.0f), glm::vec3(1.0f, 17.0f, 0.25f), glm::vec3(2.5f, 13.5f, 0.5f), glm::vec3(4.25f, 10.25f, 1.0f) };
				state.PreviousPoints = { glm::vec3(0.25f, 20.0f, 0.0f), glm::vec3(0.75f, 17.0f, 0.0f), glm::vec3(2.0f, 13.5f, 0.25f), glm::vec3(4.0f, 10.0f, 0.75f) };
				state.StartBody = hoist.GetUUID();
				state.StartAnchor = glm::vec3(0.0f, -0.5f, 0.0f);
				state.EndAttached = true;
				state.EndBody = load.GetUUID();
				state.EndAnchor = glm::vec3(0.0f, 0.25f, 0.0f);
				Entity west = place("West", glm::vec3(-8.0f, 3.0f, -4.0f), level);
				Entity east = place("East", glm::vec3(8.0f, 3.0f, -4.0f), level);
				west.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = east.GetUUID(), .Anchor = glm::vec3(0.0f, 0.5f, 0.0f), .ConnectedAnchor = glm::vec3(0.0f, 0.5f, 0.0f), .Length = 16.8f, .MaxLength = 100.0f, .Radius = 0.015f });
				west.AddComponent<RopeRendererComponent>(RopeRendererComponent{ .MinScreenWidth = 4.0f });
				TransformSystem::Update(scene);
				return Ropes{ .Hoist = hoist.GetUUID(), .Line = west.GetUUID() };
			};
			Test::SceneTestFixture homeFixture;
			Test::SceneTestFixture farFixture;
			const Ropes home = build(homeFixture.GetScene(), false);
			const Ropes far = build(farFixture.GetScene(), true);
			for (const float alpha : { 0.0f, 0.5f, 1.0f })
			{
				CAPTURE(alpha);
				const Result<RenderSnapshot> homeSnapshot = ExtractRenderSnapshot(homeFixture.GetScene(), { .Alpha = alpha });
				REQUIRE_MESSAGE(homeSnapshot.has_value(), homeSnapshot.error().ToString());
				const Result<RenderSnapshot> farSnapshot = ExtractRenderSnapshot(farFixture.GetScene(), { .Alpha = alpha });
				REQUIRE_MESSAGE(farSnapshot.has_value(), farSnapshot.error().ToString());
				CHECK(homeSnapshot->Origin == glm::dvec3(0.0));
				CHECK(farSnapshot->Origin == offset);
				REQUIRE(farSnapshot->HasCamera);
				CHECK(farSnapshot->Camera.Position == homeSnapshot->Camera.Position);
				for (const auto& [homeRope, farRope] : { std::pair(home.Hoist, far.Hoist), std::pair(home.Line, far.Line) })
				{
					const MeshDrawItem* homeItem = FindRopeItem(*homeSnapshot, homeRope);
					const MeshDrawItem* farItem = FindRopeItem(*farSnapshot, farRope);
					REQUIRE(homeItem != nullptr);
					REQUIRE(farItem != nullptr);
					REQUIRE(farItem->JointPalette.size() == RopeTubeRings);
					CHECK(glm::length(glm::vec3(farItem->World[3])) < 30.0f);
					CHECK(farItem->World == homeItem->World);
					CHECK(farItem->JointPalette == homeItem->JointPalette);
				}
			}
		}

		// U01's rule: a 5 mm rope (Radius 0.005) 100 m off across a 1080p view is 0.05 pixels wide, so drawn at its Radius it
		// covers few pixel centres; at MinScreenWidth 1.5 every column along its span holds a covered pixel (a glowing material
		// over a black clear), and at MinScreenWidth 0 most do not.
		TEST_CASE("RopeRenderer: a 5 mm rope 100 m from the camera covers a pixel along its whole span at 1080p" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			RopeRendererComponent renderer{};
			renderer.Material.SetHandle(GlowMaterial);
			const Entity rope = AddRopeScene(scene, 80.0f, 0.0f, 100.0f, 80.5f, 0.005f, renderer);
			{
				Test::InMemoryAssetManager assets;
				assets.Publish(BuiltinAssetHandles::RopeTubeMesh, CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::RopeTube)));
				MaterialData glow;
				glow.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
				glow.Emissive = glm::vec3(1.0f);
				assets.Publish(GlowMaterial, CreateRef<MaterialData>(std::move(glow)));
				GpuResourceCache cache(device, assets);
				Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(device, gpu.GetPipelines());
				REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
				Result<Scope<ViewportCapture>> capture = ViewportCapture::CreateForScenes(device, **pipelines, cache, assets);
				REQUIRE_MESSAGE(capture.has_value(), capture.error().ToString());

				const auto measure = [&]()
				{
					Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Width = 1920, .Height = 1080 });
					REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
					REQUIRE(snapshot->HasCamera);
					snapshot->Environment.FallbackColor = glm::vec3(0.0f);
					const MeshDrawItem* item = FindRopeItem(*snapshot, rope.GetUUID());
					REQUIRE(item != nullptr);
					const Result<Image> image = (*capture)->Capture({ .Width = 1920, .Height = 1080 }, *snapshot);
					REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
					REQUIRE(image->Width == 1920);
					REQUIRE(image->Height == 1080);
					return MeasureRopeCoverage(*image, *snapshot, *item);
				};
				const RopeColumnCoverage kept = measure();
				INFO("MinScreenWidth 1.5: " << kept.Covered << " of " << kept.Columns << " columns covered");
				CHECK(kept.Columns > 600);
				CHECK(kept.Covered == kept.Columns);

				rope.Patch<RopeRendererComponent>([](RopeRendererComponent& component)
				{
					component.MinScreenWidth = 0.0f;
				});
				const RopeColumnCoverage bare = measure();
				INFO("MinScreenWidth 0: " << bare.Covered << " of " << bare.Columns << " columns covered");
				CHECK(bare.Columns == kept.Columns);
				CHECK(bare.Covered * 2 < bare.Columns);
			}
			device.RunGarbageCollection();
		}

		// The joint palette of a sagging rope seen from 30 m (its rings at MinScreenWidth's radius) deforms the RopeTube in the
		// Skinning pass to DeformMeshVertices' result within 1e-4 per component (the GPU's fused multiply-adds and square
		// roots, as SkinningPass' own case), and that reference is the tube: each vertex at its ring's drawn radius from the
		// ring's centre, across the cable, its normal pointing straight out from the centre.
		TEST_CASE("RopeRenderer: the deform pass places the tube within tolerance of the CPU reference" * doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const Entity rope = AddRopeScene(scene, 12.0f, 2.0f, 30.0f, 14.0f, 0.005f, RopeRendererComponent{});
			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Width = 1280, .Height = 720 });
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			const MeshDrawItem* item = FindRopeItem(*snapshot, rope.GetUUID());
			REQUIRE(item != nullptr);
			REQUIRE(item->JointPalette.size() == RopeTubeRings);
			const Ref<MeshData> tube = CreateRef<MeshData>(GenerateBuiltinMesh(BuiltinMesh::RopeTube));
			const Result<std::vector<MeshVertex>> reference = DeformMeshVertices(*tube, item->JointPalette, {});
			REQUIRE_MESSAGE(reference.has_value(), reference.error().ToString());
			const uint32_t vertexCount = static_cast<uint32_t>(tube->Vertices.size());
			REQUIRE(reference->size() == vertexCount);

			// The reference is the tube.
			for (uint32_t index = 0; index < vertexCount; ++index)
			{
				CAPTURE(index);
				const uint32_t ring = tube->Skin[index].Joints[0];
				REQUIRE(ring < RopeTubeRings);
				const glm::mat4& joint = item->JointPalette[ring];
				const float height = static_cast<float>(ring) / static_cast<float>(RopeTubeRings - 1) - 0.5f;
				const glm::vec3 centre(joint * glm::vec4(0.0f, height, 0.0f, 1.0f));
				const glm::vec3 tangent = glm::normalize(glm::vec3(joint[1]));
				const float radius = 0.5f * glm::length(glm::vec3(joint[0]));
				const glm::vec3 out = (*reference)[index].Position - centre;
				CHECK(glm::length(out) == doctest::Approx(radius).epsilon(1.0e-3));
				CHECK(std::abs(glm::dot(out, tangent)) < 1.0e-3f * radius);
				CHECK(glm::dot((*reference)[index].Normal, glm::normalize(out)) > 0.9999f);
			}

			{
				Test::InMemoryAssetManager assets;
				assets.Publish(BuiltinAssetHandles::RopeTubeMesh, tube);
				GpuResourceCache cache(device, assets);
				const GpuMesh& mesh = cache.GetMesh(BuiltinAssetHandles::RopeTubeMesh);
				REQUIRE_FALSE(mesh.IsPlaceholder);
				REQUIRE(mesh.SkinBuffer);
				REQUIRE(mesh.SkinJointCount == RopeTubeRings);
				Result<Scope<SkinningPass>> pass = SkinningPass::Create(device, gpu.GetPipelines());
				REQUIRE_MESSAGE(pass.has_value(), pass.error().ToString());
				Result<nvrhi::BufferHandle> vertices = device.CreateBuffer(SkinningPass::GetVerticesDesc(vertexCount));
				Result<nvrhi::BufferHandle> previous = device.CreateBuffer(SkinningPass::GetPreviousPositionsDesc(vertexCount));
				Result<nvrhi::BufferHandle> palette = device.CreateBuffer(SkinningPass::GetPaletteDesc(RopeTubeRings));
				Result<nvrhi::BufferHandle> weights = device.CreateBuffer(SkinningPass::GetMorphWeightsDesc());
				REQUIRE(vertices.has_value());
				REQUIRE(previous.has_value());
				REQUIRE(palette.has_value());
				REQUIRE(weights.has_value());
				PassBindingCache bindings;
				RenderStats stats;
				RenderRecordingContext recording(stats, []()
				{
					return 0.0;
				});
				Result<nvrhi::CommandListHandle> list = device.CreateCommandList();
				REQUIRE(list.has_value());
				(*list)->open();
				const SkinningPassInputs inputs{ .SourceVertices = mesh.VertexBuffer,
					.Skin = mesh.SkinBuffer,
					.Morphs = mesh.MorphBuffer,
					.Palette = item->JointPalette,
					.MorphWeights = {},
					.PaletteBuffer = *palette,
					.MorphWeightBuffer = *weights,
					.Vertices = *vertices,
					.PreviousPositions = *previous,
					.VertexCount = vertexCount,
					.SkinJointCount = RopeTubeRings,
					.MorphTargetCount = 0,
					.FirstDeform = true };
				const std::vector<Status> recorded = (*pass)->Record(**list, recording, bindings, std::span(&inputs, 1));
				(*list)->close();
				device.ExecuteCommandList(**list);
				device.WaitForIdle();
				REQUIRE(recorded.size() == 1);
				REQUIRE_MESSAGE(recorded[0].has_value(), recorded[0].error().ToString());
				const Result<std::vector<std::byte>> bytes = Test::ReadBufferBytes(device, **vertices, vertexCount * sizeof(MeshVertex));
				REQUIRE_MESSAGE(bytes.has_value(), bytes.error().ToString());
				std::vector<MeshVertex> deformed(vertexCount);
				std::memcpy(deformed.data(), bytes->data(), bytes->size());
				for (uint32_t index = 0; index < vertexCount; ++index)
				{
					CAPTURE(index);
					const glm::vec3 position = glm::abs(deformed[index].Position - (*reference)[index].Position);
					const glm::vec3 normal = glm::abs(deformed[index].Normal - (*reference)[index].Normal);
					CHECK(std::max({ position.x, position.y, position.z }) <= 1.0e-4f);
					CHECK(std::max({ normal.x, normal.y, normal.z }) <= 1.0e-4f);
					CHECK(deformed[index].TexCoord == (*reference)[index].TexCoord);
				}
			}
			device.RunGarbageCollection();
		}
	}

}
