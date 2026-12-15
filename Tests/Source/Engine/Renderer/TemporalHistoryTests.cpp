#include "TestsPCH.h"

#include "Engine/Renderer/TemporalHistory.h"

#include "Engine/Core/UUID.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <limits>
#include <set>
#include <utility>

// The temporal-state section's view history (M26, C26.1, R-TAA-VEL, R-TAA; Docs/Decisions/0037-m26-contract.md decisions 10
// and 11, stream X-C): the jitter sequence, the history's previous camera and worlds, and the captures' warm-up rule; and
// M33's particles' previous positions (Docs/Decisions/0048-m33-particle-look.md decision 6).

namespace Engine {

	namespace {

		// A Lit snapshot with TAA, a camera at `cameraX` and two mesh items, the second moving with `offset`.
		RenderSnapshot MakeSnapshot(float cameraX, float offset)
		{
			RenderSnapshot snapshot;
			snapshot.HasCamera = true;
			snapshot.Camera.View = glm::translate(glm::mat4(1.0f), glm::vec3(-cameraX, 0.0f, -5.0f));
			snapshot.Camera.ViewportWidth = 320;
			snapshot.Camera.ViewportHeight = 180;
			snapshot.Post.AntiAliasing = RenderAntiAliasing::Taa;
			MeshDrawItem still;
			still.Entity = UUID(0xA1);
			MeshDrawItem moving;
			moving.Entity = UUID(0xB2);
			moving.World = glm::translate(glm::mat4(1.0f), glm::vec3(offset, 0.0f, 0.0f));
			snapshot.Meshes.push_back(still);
			snapshot.Meshes.push_back(moving);
			return snapshot;
		}

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("TemporalHistory: the jitter is the Halton (2, 3) sequence centred on the pixel")
		{
			// Halton index 1: (1/2, 1/3); index 2: (1/4, 2/3); minus 0.5.
			CHECK(GetTaaJitter(0) == glm::vec2(0.0f, 1.0f / 3.0f - 0.5f));
			CHECK(GetTaaJitter(1) == glm::vec2(-0.25f, 2.0f / 3.0f - 0.5f));
			CHECK(GetTaaJitter(TaaJitterSequenceLength) == GetTaaJitter(0));
			std::set<std::pair<float, float>> distinct;
			for (uint32_t frame = 0; frame < TaaJitterSequenceLength; ++frame)
			{
				const glm::vec2 jitter = GetTaaJitter(frame);
				CHECK(jitter.x > -0.5f);
				CHECK(jitter.x < 0.5f);
				CHECK(jitter.y > -0.5f);
				CHECK(jitter.y < 0.5f);
				distinct.insert({ jitter.x, jitter.y });
			}
			CHECK(distinct.size() == TaaJitterSequenceLength);
		}

		TEST_CASE("TemporalHistory: a view's history fills the previous camera and worlds by entity, and a reset or a cut empties them")
		{
			RenderViewHistory history;
			RenderSnapshot first = MakeSnapshot(0.0f, 0.0f);
			history.Apply(first, 0.016f);
			// The first frame is a reset: no previous data, no delta, frame 0's jitter.
			CHECK_FALSE(first.Camera.PreviousViewProjection.has_value());
			CHECK_FALSE(first.Meshes[0].PreviousWorld.has_value());
			CHECK(first.Camera.DeltaTime == 0.0f);
			CHECK(first.Camera.Jitter == GetTaaJitter(0));

			RenderSnapshot second = MakeSnapshot(1.0f, 2.0f);
			history.Apply(second, 0.016f);
			REQUIRE(second.Camera.PreviousViewProjection.has_value());
			CHECK(*second.Camera.PreviousViewProjection == first.Camera.Projection * first.Camera.View);
			REQUIRE(second.Meshes[1].PreviousWorld.has_value());
			CHECK(*second.Meshes[1].PreviousWorld == glm::mat4(1.0f));
			CHECK(second.Camera.DeltaTime == 0.016f);
			CHECK(second.Camera.Jitter == GetTaaJitter(1));
			CHECK(history.GetFrame() == 1);

			// A reset empties the next frame's history; so does a camera cut (another camera entity).
			history.Reset();
			RenderSnapshot afterReset = MakeSnapshot(1.0f, 2.0f);
			history.Apply(afterReset, 0.016f);
			CHECK_FALSE(afterReset.Camera.PreviousViewProjection.has_value());
			CHECK(afterReset.Camera.Jitter == GetTaaJitter(0));
			RenderSnapshot cut = MakeSnapshot(1.0f, 2.0f);
			cut.Camera.Entity = UUID(0xC3);
			history.Apply(cut, 0.016f);
			CHECK_FALSE(cut.Camera.PreviousViewProjection.has_value());

			// Without TAA, or in pixel-art mode, nothing is jittered.
			RenderSnapshot pixelArt = MakeSnapshot(1.0f, 2.0f);
			pixelArt.Camera.Entity = UUID(0xC3);
			pixelArt.Output.PixelArt = true;
			history.Apply(pixelArt, 0.016f);
			CHECK(pixelArt.Camera.Jitter == glm::vec2(0.0f));
		}

		// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3C): the rule changes, so the case changes in place, its
		// name with it: a volumetric fog (its Fog and VolumetricFog enabled) warms up too, in pixel-art mode as well.
		TEST_CASE("TemporalHistory: captures warm up only with TAA, auto-exposure or a volumetric fog in a Lit view")
		{
			RenderSnapshot snapshot = MakeSnapshot(0.0f, 0.0f);
			CHECK(NeedsTemporalWarmup(snapshot));
			snapshot.Output.PixelArt = true;
			CHECK_FALSE(NeedsTemporalWarmup(snapshot));
			// Pixel-art mode ignores auto-exposure too (M18's exposure 1, decision 10).
			snapshot.Post.ExposureMode = RenderExposureMode::Auto;
			CHECK_FALSE(NeedsTemporalWarmup(snapshot));
			// Auto-exposure alone warms up outside pixel-art mode, in a Lit view only.
			snapshot.Output.PixelArt = false;
			snapshot.Post.AntiAliasing = RenderAntiAliasing::Fxaa;
			CHECK(NeedsTemporalWarmup(snapshot));
			snapshot.DebugView = RenderDebugView::Albedo;
			CHECK_FALSE(NeedsTemporalWarmup(snapshot));
			snapshot = MakeSnapshot(0.0f, 0.0f);
			snapshot.Post.AntiAliasing = RenderAntiAliasing::Fxaa;
			CHECK_FALSE(NeedsTemporalWarmup(snapshot));
			CHECK(CaptureWarmupFrames == TaaJitterSequenceLength);
			// The renderer's temporal passes never run in the wireframe or without a camera, so neither warms up.
			snapshot = MakeSnapshot(0.0f, 0.0f);
			snapshot.Flags = RenderViewFlags::Wireframe;
			CHECK_FALSE(NeedsTemporalWarmup(snapshot));
			snapshot = MakeSnapshot(0.0f, 0.0f);
			snapshot.HasCamera = false;
			CHECK_FALSE(NeedsTemporalWarmup(snapshot));

			// A volumetric fog without TAA or auto-exposure, in pixel-art mode too; not without its Fog, in a debug view, the
			// wireframe or without a camera.
			RenderSnapshot volume = MakeSnapshot(0.0f, 0.0f);
			volume.Post.AntiAliasing = RenderAntiAliasing::Fxaa;
			volume.Post.ExposureMode = RenderExposureMode::Manual;
			volume.VolumetricFog.Enabled = true;
			CHECK_FALSE(NeedsTemporalWarmup(volume));
			volume.Fog.Enabled = true;
			CHECK(NeedsTemporalWarmup(volume));
			volume.Output.PixelArt = true;
			CHECK(NeedsTemporalWarmup(volume));
			volume.DebugView = RenderDebugView::Albedo;
			CHECK_FALSE(NeedsTemporalWarmup(volume));
			volume.DebugView = RenderDebugView::Lit;
			volume.Flags = RenderViewFlags::Wireframe;
			CHECK_FALSE(NeedsTemporalWarmup(volume));
			volume.Flags = RenderViewFlags::None;
			volume.HasCamera = false;
			CHECK_FALSE(NeedsTemporalWarmup(volume));
		}

		// Stream X-C's rules beside the contract's: items of one entity match in order and an item the previous frame did not
		// see has no previous world; a previous world that is not finite is not used; a delta time that is negative or not
		// finite is 0; a snapshot without a camera resets the next frame too; and a camera of another projection kind or
		// viewport size is a cut.
		TEST_CASE("TemporalHistory: items match by entity in order, and what cannot be continued starts afresh")
		{
			RenderViewHistory history;
			RenderSnapshot first = MakeSnapshot(0.0f, 1.0f);
			MeshDrawItem twin;
			twin.Entity = UUID(0xB2);
			twin.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 7.0f, 0.0f));
			first.Meshes.push_back(twin);
			first.Meshes[0].World = glm::mat4(std::numeric_limits<float>::infinity());
			history.Apply(first, 0.016f);

			RenderSnapshot second = MakeSnapshot(0.0f, 3.0f);
			MeshDrawItem newcomer;
			newcomer.Entity = UUID(0xD4);
			second.Meshes.push_back(twin);
			second.Meshes.push_back(newcomer);
			history.Apply(second, -1.0f);
			CHECK_FALSE(second.Meshes[0].PreviousWorld.has_value()); // its previous world was not finite
			REQUIRE(second.Meshes[1].PreviousWorld.has_value());
			CHECK(*second.Meshes[1].PreviousWorld == glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
			REQUIRE(second.Meshes[2].PreviousWorld.has_value());
			CHECK(*second.Meshes[2].PreviousWorld == twin.World);
			CHECK_FALSE(second.Meshes[3].PreviousWorld.has_value());
			CHECK(second.Camera.DeltaTime == 0.0f);
			RenderSnapshot nonFinite = MakeSnapshot(0.0f, 3.0f);
			history.Apply(nonFinite, std::numeric_limits<float>::quiet_NaN());
			CHECK(nonFinite.Camera.DeltaTime == 0.0f);
			CHECK(nonFinite.Camera.PreviousViewProjection.has_value());

			// No camera: a reset, and so is the next frame.
			RenderSnapshot cameraless = MakeSnapshot(0.0f, 3.0f);
			cameraless.HasCamera = false;
			history.Apply(cameraless, 0.016f);
			CHECK_FALSE(cameraless.Camera.PreviousViewProjection.has_value());
			RenderSnapshot after = MakeSnapshot(0.0f, 3.0f);
			history.Apply(after, 0.016f);
			CHECK_FALSE(after.Camera.PreviousViewProjection.has_value());
			CHECK_FALSE(after.Meshes[1].PreviousWorld.has_value());

			// Another projection kind or viewport size is a cut.
			RenderSnapshot orthographic = MakeSnapshot(0.0f, 3.0f);
			orthographic.Camera.ProjectionKind = RenderProjection::Orthographic;
			history.Apply(orthographic, 0.016f);
			CHECK_FALSE(orthographic.Camera.PreviousViewProjection.has_value());
			RenderSnapshot resized = orthographic;
			resized.Camera.ViewportWidth = 640;
			history.Apply(resized, 0.016f);
			CHECK_FALSE(resized.Camera.PreviousViewProjection.has_value());
			RenderSnapshot continued = resized;
			history.Apply(continued, 0.016f);
			CHECK(continued.Camera.PreviousViewProjection.has_value());
			CHECK(continued.Camera.DeltaTime == 0.016f);
		}

		// M33 (decision 6): what a particle's motion vectors start from is where the view drew it last, matched by its
		// emitter and its serial, so a particle that died, a newcomer and another emitter's particle of the same serial never
		// borrow a position, and a reset forgets them all.
		TEST_CASE("TemporalHistory: a particle's previous position is its drawn position in the view's last render, matched by emitter and serial")
		{
			const auto addEmitter = [](RenderSnapshot& snapshot, UUID entity, std::initializer_list<std::pair<uint64_t, float>> particles)
			{
				snapshot.ParticleEmitters.push_back(ParticleEmitterItem{ .First = static_cast<uint32_t>(snapshot.Particles.size()),
					.Count = static_cast<uint32_t>(particles.size()),
					.Entity = entity });
				for (const auto& [serial, x] : particles)
					snapshot.Particles.push_back(
						ParticleItem{ .Position = glm::vec3(x, 1.0f, 0.0f), .Size = 0.25f, .Rotation = 0.5f, .Velocity = glm::vec3(0.0f, 2.0f, 0.0f), .Serial = serial });
			};
			RenderViewHistory history;
			RenderSnapshot first = MakeSnapshot(0.0f, 0.0f);
			addEmitter(first, UUID(0xE1), { { 4, 1.0f }, { 5, 2.0f }, { 7, 3.0f } });
			addEmitter(first, UUID(0xE2), { { 5, 50.0f } });
			history.Apply(first, 0.016f);
			for (const ParticleItem& particle : first.Particles)
				CHECK_FALSE(particle.Previous.has_value()); // the history's first frame is a reset

			// Serial 4 died and 8 is new; the second emitter's serial 5 is its own.
			RenderSnapshot second = MakeSnapshot(0.0f, 0.0f);
			addEmitter(second, UUID(0xE2), { { 5, 51.0f }, { 6, 60.0f } });
			addEmitter(second, UUID(0xE1), { { 5, 2.5f }, { 7, 3.5f }, { 8, 0.0f } });
			history.Apply(second, 0.016f);
			REQUIRE(second.Particles.size() == 5);
			REQUIRE(second.Particles[0].Previous.has_value());
			CHECK(second.Particles[0].Previous->Position == glm::vec3(50.0f, 1.0f, 0.0f));
			CHECK_FALSE(second.Particles[1].Previous.has_value());
			REQUIRE(second.Particles[2].Previous.has_value());
			CHECK(second.Particles[2].Previous->Position == glm::vec3(2.0f, 1.0f, 0.0f));
			// The previous draw carries the size, angle and velocity too, from which the previous corners are laid.
			CHECK(second.Particles[2].Previous->Size == 0.25f);
			CHECK(second.Particles[2].Previous->Rotation == 0.5f);
			CHECK(second.Particles[2].Previous->Velocity == glm::vec3(0.0f, 2.0f, 0.0f));
			REQUIRE(second.Particles[3].Previous.has_value());
			CHECK(second.Particles[3].Previous->Position == glm::vec3(3.0f, 1.0f, 0.0f));
			CHECK_FALSE(second.Particles[4].Previous.has_value());

			// The same snapshot again (a capture's warm-up) draws no motion: each particle's previous position is its own.
			RenderSnapshot again = second;
			history.Apply(again, 0.0f);
			for (const ParticleItem& particle : again.Particles)
			{
				REQUIRE(particle.Previous.has_value());
				CHECK(particle.Previous->Position == particle.Position);
			}

			// A reset forgets every particle, and a position that was not finite is no previous position.
			RenderSnapshot broken = again;
			broken.Particles[0].Position = glm::vec3(std::numeric_limits<float>::infinity());
			history.Apply(broken, 0.016f);
			RenderSnapshot afterBroken = again;
			history.Apply(afterBroken, 0.016f);
			CHECK_FALSE(afterBroken.Particles[0].Previous.has_value());
			CHECK(afterBroken.Particles[1].Previous.has_value());
			history.Reset();
			RenderSnapshot reset = again;
			history.Apply(reset, 0.016f);
			for (const ParticleItem& particle : reset.Particles)
				CHECK_FALSE(particle.Previous.has_value());
		}

		// M33 (decision 6, the review's finding 3): an emitter's state made again (a disable and enable, a re-added
		// ParticleEmitter) numbers its particles from 0 again; its new incarnation keeps them from taking the positions of its
		// predecessor's particles of the same serials, even across renders that never saw the gap.
		TEST_CASE("TemporalHistory: a particle state made again never takes its predecessor's positions, its serials restarting")
		{
			const auto makeSnapshot = [](uint64_t incarnation, float x)
			{
				RenderSnapshot snapshot = MakeSnapshot(0.0f, 0.0f);
				snapshot.ParticleEmitters.push_back(ParticleEmitterItem{ .First = 0, .Count = 2, .Entity = UUID(0xE3), .Incarnation = incarnation });
				snapshot.Particles.push_back(ParticleItem{ .Position = glm::vec3(x, 0.0f, 0.0f), .Serial = 0 });
				snapshot.Particles.push_back(ParticleItem{ .Position = glm::vec3(x, 1.0f, 0.0f), .Serial = 1 });
				return snapshot;
			};
			RenderViewHistory history;
			RenderSnapshot first = makeSnapshot(1, 5.0f);
			history.Apply(first, 0.016f);
			RenderSnapshot same = makeSnapshot(1, 6.0f);
			history.Apply(same, 0.016f);
			REQUIRE(same.Particles[0].Previous.has_value());
			CHECK(same.Particles[0].Previous->Position == glm::vec3(5.0f, 0.0f, 0.0f));
			// The state was made again between renders: serials 0 and 1 are new particles.
			RenderSnapshot remade = makeSnapshot(2, -3.0f);
			history.Apply(remade, 0.016f);
			CHECK_FALSE(remade.Particles[0].Previous.has_value());
			CHECK_FALSE(remade.Particles[1].Previous.has_value());
			RenderSnapshot after = makeSnapshot(2, -2.0f);
			history.Apply(after, 0.016f);
			REQUIRE(after.Particles[1].Previous.has_value());
			CHECK(after.Particles[1].Previous->Position == glm::vec3(-3.0f, 1.0f, 0.0f));
		}

		// M47 (Docs/Decisions/0065-m47-water.md decision 3): each water's previous World and wave phases are those of the
		// previous Apply's water of the same entity, whatever their order in the snapshot; a water the previous frame did not
		// have, or whose recorded values are not finite, has none; a reset empties them all.
		TEST_CASE("TemporalHistory: a water takes its previous world and wave phases by entity, and a reset empties them")
		{
			const auto makeWater = [](uint64_t entity, float height, float phase)
			{
				WaterItem water;
				water.Entity = UUID(entity);
				water.World = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, height, 0.0f));
				water.WaveCount = 2;
				water.Waves[0].Phase = phase;
				water.Waves[1].Phase = phase + 1.0f;
				return water;
			};
			RenderViewHistory history;
			RenderSnapshot first = MakeSnapshot(0.0f, 0.0f);
			first.Waters.push_back(makeWater(0xC3, 1.0f, 0.25f));
			first.Waters.push_back(makeWater(0xA1, 2.0f, 0.5f));
			first.Waters.push_back(makeWater(0xD4, std::numeric_limits<float>::quiet_NaN(), 0.75f));
			history.Apply(first, 0.016f);
			for (const WaterItem& water : first.Waters)
			{
				CHECK_FALSE(water.PreviousWorld.has_value());
				CHECK_FALSE(water.PreviousPhases.has_value());
			}

			RenderSnapshot second = MakeSnapshot(0.0f, 0.0f);
			second.Waters.push_back(makeWater(0xA1, 2.5f, 1.5f));
			second.Waters.push_back(makeWater(0xC3, 1.5f, 1.25f));
			second.Waters.push_back(makeWater(0xE5, 3.0f, 2.0f));
			second.Waters.push_back(makeWater(0xD4, 4.0f, 2.25f));
			history.Apply(second, 0.016f);
			REQUIRE(second.Waters[0].PreviousWorld.has_value());
			CHECK((*second.Waters[0].PreviousWorld)[3].y == 2.0f);
			REQUIRE(second.Waters[0].PreviousPhases.has_value());
			CHECK((*second.Waters[0].PreviousPhases)[0] == 0.5f);
			CHECK((*second.Waters[0].PreviousPhases)[1] == 1.5f);
			REQUIRE(second.Waters[1].PreviousWorld.has_value());
			CHECK((*second.Waters[1].PreviousWorld)[3].y == 1.0f);
			CHECK((*second.Waters[1].PreviousPhases)[0] == 0.25f);
			CHECK_FALSE(second.Waters[2].PreviousWorld.has_value());
			CHECK_FALSE(second.Waters[2].PreviousPhases.has_value());
			CHECK_FALSE(second.Waters[3].PreviousWorld.has_value());
			CHECK_FALSE(second.Waters[3].PreviousPhases.has_value());

			history.Reset();
			RenderSnapshot third = MakeSnapshot(0.0f, 0.0f);
			third.Waters.push_back(makeWater(0xA1, 3.0f, 2.5f));
			history.Apply(third, 0.016f);
			CHECK_FALSE(third.Waters[0].PreviousWorld.has_value());
			CHECK_FALSE(third.Waters[0].PreviousPhases.has_value());
		}
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3G): the previous frame lives in the current origin.
		// While a view's origin stays, nothing is rebased: a still item's previous world is its world, bit for bit (zero
		// motion), and the previous camera is the float Projection * View. When the origin moves a grid step, the previous
		// camera sees the new render space through T(Origin - previous Origin) and the previous worlds, particles and waters move
		// by the previous Origin less the new one, exactly; the history keeps the origin for the host's next extraction, and a
		// reset hands none.
		TEST_CASE("TemporalHistory: an origin move rebases the previous camera, worlds, particles and waters, and a still item keeps zero motion while the origin stays")
		{
			const glm::dvec3 home(15104.0, 0.0, 15104.0);
			const glm::dvec3 moved = home + glm::dvec3(256.0, 0.0, -256.0);
			// The same absolute scene at origin `origin`: the camera at (15100.5, 3, 15110.25) looking down -Z, a still item at
			// (15107.25, 1, 15095.5), a particle at (15101.75, 2, 15098), a water at (15000, 0.5, 15200).
			const auto makeFrame = [](const glm::dvec3& origin)
			{
				const auto relative = [&origin](const glm::dvec3& absolute)
				{
					return glm::vec3(absolute - origin);
				};
				RenderSnapshot snapshot;
				snapshot.Origin = origin;
				snapshot.AnchorOrigin = origin;
				snapshot.HasCamera = true;
				snapshot.Camera.Position = relative(glm::dvec3(15100.5, 3.0, 15110.25));
				snapshot.Camera.View = glm::translate(glm::mat4(1.0f), -snapshot.Camera.Position);
				snapshot.Camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.1f, 1000.0f, 320, 180);
				snapshot.Camera.ViewportWidth = 320;
				snapshot.Camera.ViewportHeight = 180;
				MeshDrawItem still;
				still.Entity = UUID(0xA1);
				still.World = glm::translate(glm::mat4(1.0f), relative(glm::dvec3(15107.25, 1.0, 15095.5)));
				snapshot.Meshes.push_back(still);
				snapshot.ParticleEmitters.push_back(ParticleEmitterItem{ .First = 0, .Count = 1, .Entity = UUID(0xE1) });
				snapshot.Particles.push_back(ParticleItem{ .Position = relative(glm::dvec3(15101.75, 2.0, 15098.0)), .Size = 0.25f, .Serial = 3 });
				WaterItem water;
				water.Entity = UUID(0xC3);
				water.World = glm::translate(glm::mat4(1.0f), relative(glm::dvec3(15000.0, 0.5, 15200.0)));
				snapshot.Waters.push_back(water);
				return snapshot;
			};

			RenderViewHistory history;
			CHECK_FALSE(history.GetOrigin().has_value());
			RenderSnapshot first = makeFrame(home);
			history.Apply(first, 0.016f);
			REQUIRE(history.GetOrigin().has_value());
			CHECK(*history.GetOrigin() == home);

			// The origin stays: today's arithmetic, a still item's motion exactly zero.
			RenderSnapshot second = makeFrame(home);
			history.Apply(second, 0.016f);
			REQUIRE(second.Camera.PreviousViewProjection.has_value());
			CHECK(*second.Camera.PreviousViewProjection == first.Camera.Projection * first.Camera.View);
			REQUIRE(second.Meshes[0].PreviousWorld.has_value());
			CHECK(*second.Meshes[0].PreviousWorld == second.Meshes[0].World);
			REQUIRE(second.Particles[0].Previous.has_value());
			CHECK(second.Particles[0].Previous->Position == second.Particles[0].Position);
			REQUIRE(second.Waters[0].PreviousWorld.has_value());
			CHECK(*second.Waters[0].PreviousWorld == second.Waters[0].World);

			// The origin moves a grid step: the previous values arrive in the new render space, the still ones exactly where
			// they are now.
			RenderSnapshot third = makeFrame(moved);
			history.Apply(third, 0.016f);
			REQUIRE(third.Meshes[0].PreviousWorld.has_value());
			CHECK(*third.Meshes[0].PreviousWorld == third.Meshes[0].World);
			REQUIRE(third.Particles[0].Previous.has_value());
			CHECK(third.Particles[0].Previous->Position == third.Particles[0].Position);
			REQUIRE(third.Waters[0].PreviousWorld.has_value());
			CHECK(*third.Waters[0].PreviousWorld == third.Waters[0].World);
			REQUIRE(third.Camera.PreviousViewProjection.has_value());
			const glm::mat4 expected = glm::mat4(glm::dmat4(second.Camera.Projection) * glm::dmat4(second.Camera.View) * glm::translate(glm::dmat4(1.0), moved - home));
			CHECK(*third.Camera.PreviousViewProjection == expected);
			// The camera did not move: a point of the new render space projects where its previous self did, within the float
			// product's rounding.
			const glm::vec4 point(third.Meshes[0].World[3]);
			const glm::vec4 now = third.Camera.Projection * third.Camera.View * point;
			const glm::vec4 before = *third.Camera.PreviousViewProjection * point;
			for (glm::length_t component = 0; component < 4; ++component)
				CHECK(before[component] == doctest::Approx(now[component]).epsilon(1e-5));
			REQUIRE(history.GetOrigin().has_value());
			CHECK(*history.GetOrigin() == moved);

			// A reset hands no origin to the next extraction, which then chooses afresh; the reset frame rebases nothing.
			history.Reset();
			CHECK_FALSE(history.GetOrigin().has_value());
			RenderSnapshot reset = makeFrame(home);
			history.Apply(reset, 0.016f);
			CHECK_FALSE(reset.Camera.PreviousViewProjection.has_value());
			CHECK_FALSE(reset.Meshes[0].PreviousWorld.has_value());
			REQUIRE(history.GetOrigin().has_value());
			CHECK(*history.GetOrigin() == home);
		}
	}

}
