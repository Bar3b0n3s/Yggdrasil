#include "TestsPCH.h"

#include "Engine/Scene/TrailSystem.h"

#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/TrailStateComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleSystem.h"
#include "Engine/Scene/Scene.h"
#include "Support/SceneTestFixture.h"

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <vector>

// Trails (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3C): the Particles phase's recording through
// ParticleSystem::Step, which calls StepTrails before its emitter guard.

namespace Engine {

	namespace {

		constexpr float FixedDelta = 0.25f; // a coarse step, so the tests' times stay exact in binary

		// Puts `entity` at `position` this tick and `previous` the tick before, as the frame's transform update and step 0's copy
		// leave them.
		void Pose(Entity entity, const glm::vec3& position, const glm::vec3& previous)
		{
			if (!entity.HasComponent<WorldTransformComponent>())
				entity.AddComponent<WorldTransformComponent>();
			if (!entity.HasComponent<PreviousWorldTransformComponent>())
				entity.AddComponent<PreviousWorldTransformComponent>();
			entity.GetComponent<WorldTransformComponent>().Matrix = glm::translate(glm::mat4(1.0f), position);
			entity.GetComponent<PreviousWorldTransformComponent>().Matrix = glm::translate(glm::mat4(1.0f), previous);
		}

		std::vector<glm::vec3> PointPositions(const Entity& entity)
		{
			std::vector<glm::vec3> positions;
			for (const TrailPoint& point : entity.GetComponent<TrailStateComponent>().Points)
				positions.push_back(point.Position);
			return positions;
		}

		std::vector<uint64_t> PointTicks(const Entity& entity)
		{
			std::vector<uint64_t> ticks;
			for (const TrailPoint& point : entity.GetComponent<TrailStateComponent>().Points)
				ticks.push_back(point.Tick);
			return ticks;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("TrailSystem: a trail records a point at each Interval of distance or of time, and one a tick at 0")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity distance = scene.CreateEntity("Distance");
			distance.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 60.0f, .Spacing = TrailSpacing::Distance, .Interval = 1.0f, .MaxPoints = 64 });
			Entity time = scene.CreateEntity("Time");
			time.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 60.0f, .Spacing = TrailSpacing::Time, .Interval = 0.5f, .MaxPoints = 64 });
			Entity every = scene.CreateEntity("Every");
			every.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 60.0f, .Interval = 0.0f, .MaxPoints = 64 });
			ParticleSystem system(FixedDelta);
			// Moving 0.5 m a tick along X: the first phase anchors at tick 10 with one point.
			const auto poseAll = [&](uint64_t tick)
			{
				const auto at = [](uint64_t at)
				{
					return glm::vec3(0.5f * static_cast<float>(at), 0.0f, 0.0f);
				};
				for (const Entity& entity : { distance, time, every })
					Pose(entity, at(tick), at(tick - 1));
			};
			poseAll(10);
			system.Step(scene, 10);
			CHECK(system.GetStats().Trails == 3);
			CHECK(system.GetStats().TrailPoints == 3);
			for (const Entity& entity : { distance, time, every })
				CHECK(PointTicks(entity) == std::vector<uint64_t>{ 10 });
			// One phase after four ticks: tick 14's position is the WorldTransform's, 13's the PreviousWorldTransform's, 11 and 12
			// on the line between the anchor and 13's.
			poseAll(14);
			system.Step(scene, 14);
			CHECK(PointTicks(distance) == std::vector<uint64_t>{ 10, 12, 14 });
			CHECK(PointPositions(distance)[1] == glm::vec3(6.0f, 0.0f, 0.0f));
			CHECK(PointTicks(time) == std::vector<uint64_t>{ 10, 12, 14 });
			CHECK(PointTicks(every) == std::vector<uint64_t>{ 10, 11, 12, 13, 14 });
			CHECK(PointPositions(every)[1] == glm::vec3(5.5f, 0.0f, 0.0f));
			CHECK(PointPositions(every)[3] == glm::vec3(6.5f, 0.0f, 0.0f));
			CHECK(system.GetStats().TrailPoints == 11);
			// Time spacing records by time even standing still; distance spacing does not.
			for (const Entity& entity : { distance, time, every })
				Pose(entity, glm::vec3(7.0f, 0.0f, 0.0f), glm::vec3(7.0f, 0.0f, 0.0f));
			system.Step(scene, 16);
			CHECK(PointTicks(distance) == std::vector<uint64_t>{ 10, 12, 14 });
			CHECK(PointTicks(time) == std::vector<uint64_t>{ 10, 12, 14, 16 });
			CHECK(PointTicks(every).size() == 7);
		}

		TEST_CASE("TrailSystem: points past Lifetime or MaxPoints drop, and a trail that is not Emitting records none")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity aging = scene.CreateEntity("Aging");
			aging.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 1.0f, .Interval = 0.0f, .MaxPoints = 64 });
			Entity capped = scene.CreateEntity("Capped");
			capped.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 60.0f, .Interval = 0.0f, .MaxPoints = 3 });
			Entity idle = scene.CreateEntity("Idle");
			idle.AddComponent<TrailComponent>(TrailComponent{ .Emitting = false, .Lifetime = 60.0f, .Interval = 0.0f, .MaxPoints = 64 });
			ParticleSystem system(FixedDelta);
			for (uint64_t tick = 1; tick <= 8; ++tick)
			{
				for (const Entity& entity : { aging, capped, idle })
					Pose(entity, glm::vec3(static_cast<float>(tick), 0.0f, 0.0f), glm::vec3(static_cast<float>(tick - 1), 0.0f, 0.0f));
				system.Step(scene, tick);
			}
			// Lifetime 1 s is four ticks: at tick 8 the points of ticks 5 to 8 are younger.
			CHECK(PointTicks(aging) == std::vector<uint64_t>{ 5, 6, 7, 8 });
			CHECK(PointTicks(capped) == std::vector<uint64_t>{ 6, 7, 8 });
			CHECK(PointTicks(idle).empty());
			// Emitting again: the next phase records again.
			idle.Patch<TrailComponent>([](TrailComponent& trail)
			{
				trail.Emitting = true;
			});
			Pose(idle, glm::vec3(9.0f, 0.0f, 0.0f), glm::vec3(8.0f, 0.0f, 0.0f));
			system.Step(scene, 9);
			CHECK(PointTicks(idle) == std::vector<uint64_t>{ 9 });
		}

		TEST_CASE("TrailSystem: a world pause holds a trail, and a removed or disabled Trail drops its points")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity wake = scene.CreateEntity("Wake");
			wake.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 2.0f, .Interval = 0.0f, .MaxPoints = 64 });
			Entity tracks = scene.CreateEntity("Tracks");
			tracks.AddComponent<DecalSetComponent>();
			REQUIRE(PlaceDecal(tracks, DecalPlacement{}, 0.0).has_value());
			ParticleSystem system(FixedDelta);
			Pose(wake, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f));
			system.Step(scene, 1);
			Pose(wake, glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
			system.Step(scene, 2);
			const std::optional<uint64_t> digest = FindTrailDigest(wake);
			REQUIRE(digest.has_value());
			// A paused world's frames run the phase at the same world tick (the session skips it altogether): nothing records or ages.
			for (int frame = 0; frame < 10; ++frame)
				system.Step(scene, 2);
			CHECK(FindTrailDigest(wake) == digest);
			CHECK(CountTrailPoints(wake) == 2);

			// Disabled: its state goes, and so does a disabled DecalSet's ring.
			wake.SetActive(false);
			tracks.SetActive(false);
			system.Step(scene, 3);
			CHECK_FALSE(wake.HasComponent<TrailStateComponent>());
			CHECK_FALSE(tracks.HasComponent<DecalSetStateComponent>());
			CHECK(system.GetStats().Trails == 0);
			// Enabled again, it starts afresh at its next phase.
			wake.SetActive(true);
			Pose(wake, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(4.0f, 0.0f, 0.0f));
			system.Step(scene, 5);
			CHECK(PointTicks(wake) == std::vector<uint64_t>{ 5 });
			// Removed: its state goes too; a DecalSet removed drops its ring.
			tracks.SetActive(true);
			REQUIRE(PlaceDecal(tracks, DecalPlacement{}, 0.0).has_value());
			wake.RemoveComponent<TrailComponent>();
			tracks.RemoveComponent<DecalSetComponent>();
			system.Step(scene, 6);
			CHECK_FALSE(wake.HasComponent<TrailStateComponent>());
			CHECK_FALSE(tracks.HasComponent<DecalSetStateComponent>());
			CHECK_FALSE(FindTrailDigest(wake).has_value());
		}

		TEST_CASE("TrailSystem: a trail records its points in a scene without a ParticleEmitter")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			REQUIRE(scene.GetRegistry().view<ParticleEmitterComponent>().empty());
			Entity wake = scene.CreateEntity("Wake");
			wake.AddComponent<TrailComponent>(TrailComponent{ .Interval = 0.0f });
			ParticleSystem system(FixedDelta);
			for (uint64_t tick = 1; tick <= 3; ++tick)
			{
				Pose(wake, glm::vec3(static_cast<float>(tick), 0.0f, 0.0f), glm::vec3(static_cast<float>(tick - 1), 0.0f, 0.0f));
				system.Step(scene, tick);
			}
			REQUIRE(wake.HasComponent<TrailStateComponent>());
			CHECK(CountTrailPoints(wake) == 3);
			CHECK(system.GetStats().Trails == 1);
			CHECK(system.GetStats().TrailPoints == 3);
			CHECK(system.GetStats().Emitters == 0);
		}

		// The keys: Width and Color times the keys' values, linear between them, held outside them, RGB times Intensity.
		TEST_CASE("TrailSystem: a trail's width and colour follow its keys, its colour times Intensity")
		{
			TrailComponent trail{ .Width = 2.0f, .Color = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .Intensity = 4.0f };
			CHECK(EvaluateTrailWidth(trail, 0.5f) == 2.0f);
			CHECK(EvaluateTrailColor(trail, 0.5f) == glm::vec4(2.0f, 2.0f, 2.0f, 1.0f));
			trail.WidthKeys = { ParticleSizeKey{ .Time = 0.25f, .Size = 1.0f }, ParticleSizeKey{ .Time = 0.75f, .Size = 0.0f } };
			trail.ColorKeys = { ParticleColorKey{ .Time = 0.0f, .Color = glm::vec4(1.0f) }, ParticleColorKey{ .Time = 1.0f, .Color = glm::vec4(0.0f) } };
			CHECK(EvaluateTrailWidth(trail, 0.0f) == 2.0f);
			CHECK(EvaluateTrailWidth(trail, 0.5f) == 1.0f);
			CHECK(EvaluateTrailWidth(trail, 1.0f) == 0.0f);
			CHECK(EvaluateTrailWidth(trail, 7.0f) == 0.0f);
			CHECK(EvaluateTrailColor(trail, 0.5f) == glm::vec4(1.0f, 1.0f, 1.0f, 0.5f));
		}
	}

}
