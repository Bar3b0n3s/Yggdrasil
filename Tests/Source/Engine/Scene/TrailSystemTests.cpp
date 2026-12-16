#include "TestsPCH.h"

#include "Engine/Scene/TrailSystem.h"

#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/TrailStateComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/SceneTestFixture.h"

#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// Trails (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3C): the Particles phase's recording through
// ParticleSystem::Step, which calls StepTrails before its emitter guard.

namespace Engine {

	namespace {

		constexpr float FixedDelta = 0.25f; // a coarse step, so the tests' times stay exact in binary

		// Puts `entity` at `position` this tick and `previous` the tick before, as the frame's transform update and step 0's copy
		// leave them (M68: with their precise translations, a root's float translation).
		void Pose(Entity entity, const glm::vec3& position, const glm::vec3& previous)
		{
			if (!entity.HasComponent<WorldTransformComponent>())
				entity.AddComponent<WorldTransformComponent>();
			if (!entity.HasComponent<PreviousWorldTransformComponent>())
				entity.AddComponent<PreviousWorldTransformComponent>();
			entity.GetComponent<WorldTransformComponent>().Matrix = glm::translate(glm::mat4(1.0f), position);
			entity.GetComponent<WorldTransformComponent>().Translation = glm::dvec3(position);
			entity.GetComponent<PreviousWorldTransformComponent>().Matrix = glm::translate(glm::mat4(1.0f), previous);
			entity.GetComponent<PreviousWorldTransformComponent>().Translation = glm::dvec3(previous);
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

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): a trail records its points relative to its
		// Anchor, from its entity's precise translation. A rotor tip, a child of a rotor 21.2 km out, keeps its points within
		// 0.01 mm of the tip's precise path (the float world matrix rounds it to a millimetre there); a root trail at home keeps
		// an Anchor of 0 and records its float translations bit for bit, as before M68; a jet crossing anchor cells keeps every
		// point where it was recorded, the points shifted by each move of the anchor exactly.
		TEST_CASE("TrailSystem: a trail's points are recorded relative to its anchor, bit-identical at home and as precise far out")
		{
			Test::SceneTestFixture fixture(1, true);
			Scene& scene = fixture.GetScene();
			Entity rotor = scene.CreateEntity("Rotor");
			Entity tip = scene.CreateEntity("Tip", rotor);
			tip.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(4.0f, 0.0f, 0.0f);
			});
			tip.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 60.0f, .Interval = 0.0f, .MaxPoints = 64 });
			Entity wake = scene.CreateEntity("Wake");
			wake.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 60.0f, .Interval = 0.0f, .MaxPoints = 64 });
			Entity jet = scene.CreateEntity("Jet");
			jet.AddComponent<TrailComponent>(TrailComponent{ .Lifetime = 60.0f, .Interval = 0.0f, .MaxPoints = 64 });
			ParticleSystem system(FixedDelta);
			std::vector<glm::dvec3> tipPath;
			std::vector<glm::vec3> wakePath;
			std::vector<glm::vec3> jetPath;
			for (uint64_t tick = 1; tick <= 12; ++tick)
			{
				// The session's step 0 copy, then this tick's poses.
				for (const auto [entity, world] : scene.GetRegistry().view<WorldTransformComponent>().each())
					scene.GetRegistry().emplace_or_replace<PreviousWorldTransformComponent>(entity, world.Matrix, world.Translation);
				const auto at = static_cast<float>(tick);
				rotor.Patch<TransformComponent>([at](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(15000.0f + 0.37f * at, 40.0f, 15000.0f - 0.29f * at);
					transform.Rotation = TransformSystem::QuaternionFromEulerDegrees(glm::vec3(0.0f, 23.0f * at, 0.0f));
				});
				wake.Patch<TransformComponent>([at](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(10.0f + 0.37f * at, 2.0f, -5.0f - 0.29f * at);
				});
				jet.Patch<TransformComponent>([at](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(15000.0f + 61.5f * at, 300.25f, 7900.0f);
				});
				TransformSystem::Update(scene);
				system.Step(scene, tick);
				tipPath.push_back(tip.GetComponent<WorldTransformComponent>().Translation);
				wakePath.push_back(glm::vec3(wake.GetComponent<WorldTransformComponent>().Matrix[3]));
				jetPath.push_back(glm::vec3(jet.GetComponent<WorldTransformComponent>().Matrix[3]));
			}

			// The tip, far out: within 0.01 mm of its precise path.
			const TrailStateComponent& tipState = tip.GetComponent<TrailStateComponent>();
			CHECK(tipState.Anchor == glm::dvec3(15104.0, 0.0, 15104.0));
			REQUIRE(tipState.Points.size() == tipPath.size());
			for (size_t index = 0; index < tipPath.size(); ++index)
			{
				CAPTURE(index);
				CHECK(glm::length(tipState.Anchor + glm::dvec3(tipState.Points[index].Position) - tipPath[index]) < 1e-5);
			}

			// The wake, at home: anchor 0 and its float translations bit for bit.
			const TrailStateComponent& wakeState = wake.GetComponent<TrailStateComponent>();
			CHECK(wakeState.Anchor == glm::dvec3(0.0));
			CHECK(PointPositions(wake) == wakePath);
			CHECK(wakeState.LastPosition == wakePath.back());

			// The jet, 61.5 m a tick from 15 km: its anchor moved, and every point is still where it was recorded, exactly.
			const TrailStateComponent& jetState = jet.GetComponent<TrailStateComponent>();
			CHECK(jetState.Anchor.x > 15104.0);
			REQUIRE(jetState.Points.size() == jetPath.size());
			for (size_t index = 0; index < jetPath.size(); ++index)
			{
				CAPTURE(index);
				CHECK(jetState.Anchor + glm::dvec3(jetState.Points[index].Position) == glm::dvec3(jetPath[index]));
			}
			CHECK(jetState.Anchor + glm::dvec3(jetState.LastPosition) == glm::dvec3(jetPath.back()));
			// The digest hashes the anchor away from home only: the jet's state with an anchor of 0 hashes otherwise than the
			// jet's, and so does the wake's with only its anchor moved to a grid point, while an exact copy of the wake's hashes
			// as the wake's. At home the anchor is left out, so a home trail's digest is that of its points alone, as before
			// M68: DUST_DIGEST (Decals.test.luau), which the feature suite reads, pins one committed before M68.
			const auto copyTrail = [&scene](std::string_view name, Entity source, const glm::dvec3& anchor)
			{
				Entity copy = scene.CreateEntity(name);
				copy.AddComponent<TrailComponent>(source.GetComponent<TrailComponent>());
				TrailStateComponent state = source.GetComponent<TrailStateComponent>();
				state.Anchor = anchor;
				copy.AddComponent<TrailStateComponent>(std::move(state));
				return copy;
			};
			const Entity jetHome = copyTrail("JetHome", jet, glm::dvec3(0.0));
			const Entity wakeMoved = copyTrail("WakeMoved", wake, glm::dvec3(256.0, 0.0, 0.0));
			const Entity wakeCopy = copyTrail("WakeCopy", wake, glm::dvec3(0.0));
			const std::optional<uint64_t> jetDigest = FindTrailDigest(jet);
			const std::optional<uint64_t> wakeDigest = FindTrailDigest(wake);
			REQUIRE(jetDigest.has_value());
			REQUIRE(wakeDigest.has_value());
			CHECK(FindTrailDigest(jetHome) != jetDigest);
			CHECK(FindTrailDigest(wakeMoved) != wakeDigest);
			CHECK(FindTrailDigest(wakeCopy) == wakeDigest);
		}
	}

}
