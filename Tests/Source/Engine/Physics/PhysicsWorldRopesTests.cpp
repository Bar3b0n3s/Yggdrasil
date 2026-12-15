#include "TestsPCH.h"

#include "Engine/Physics/PhysicsWorld.h"

#include "Engine/Core/DetMath.h"
#include "Engine/Core/Random.h"
#include "Engine/Physics/PhysicsJoint.h"
#include "Engine/Physics/PhysicsRope.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <vector>

// The physics world's ropes (M70, Docs/Decisions/0094-m70-ropes.md decisions 3B to 3E and 3H; Architecture §9.14): the load
// path against analytic cases (a two-body pendulum's period, a cable's stretch, a winch under load and its energy, a light
// hook under a heavy body), breaking and stalling, a free end, sleep, the cable's drag, bodies destroyed under ropes, random
// ropes and edits, priorities against creation order, the cable anchor far from the origin, and SetBodyMass in place.
// ECS-agnostic: bodies and ropes are created directly.

namespace Engine {

	namespace {

		constexpr float FixedDelta = 1.0f / 60.0f;
		constexpr float Gravity = 9.81f;

		Scope<PhysicsWorld> CreateWorld()
		{
			Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({});
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		Ref<const PhysicsShape> CreateShape(const PhysicsShapeGeometry& geometry)
		{
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .Geometry = geometry } } });
			REQUIRE_MESSAGE(shape.has_value(), shape.error().ToString());
			return std::move(*shape);
		}

		// A body of `geometry` at `position` without damping or sleep (so analytic cases hold).
		BodyHandle CreateBody(PhysicsWorld& world, const glm::vec3& position, PhysicsMotionType type = PhysicsMotionType::Dynamic, float mass = 1.0f,
			const PhysicsShapeGeometry& geometry = SphereShapeGeometry{ .Radius = 0.25f }, PhysicsDofs dofs = PhysicsDofs::All, bool allowSleeping = false)
		{
			BodyDescription description;
			description.Shape = CreateShape(geometry);
			description.MotionType = type;
			description.Pose.Position = position;
			description.Mass = mass;
			description.LinearDamping = 0.0f;
			description.AngularDamping = 0.0f;
			description.AllowSleeping = allowSleeping;
			description.AllowedDofs = dofs;
			Result<BodyHandle> body = world.CreateBody(description);
			REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
			return *body;
		}

		RopeHandle CreateRope(PhysicsWorld& world, const PhysicsRopeDescription& description)
		{
			Result<RopeHandle> rope = world.CreateRope(description);
			REQUIRE_MESSAGE(rope.has_value(), rope.error().ToString());
			return *rope;
		}

		// A rope from `body` to `connected` (the world point `end` when invalid), each at its origin.
		PhysicsRopeDescription MakeRope(BodyHandle body, BodyHandle connected, const PhysicsRopeSettings& settings, const glm::vec3& end = glm::vec3(0.0f))
		{
			PhysicsRopeDescription description;
			description.Body = body;
			description.End = PhysicsRopeEndDescription{ .ConnectedBody = connected, .ConnectedAnchor = end, .Attached = true };
			description.Settings = settings;
			return description;
		}

		void StepWorld(PhysicsWorld& world, uint32_t steps)
		{
			for (uint32_t step = 0; step < steps; ++step)
				REQUIRE(world.Step(FixedDelta, 1).has_value());
		}

		// The settings of a cable of `length` m that holds loads from 0 to MaxLength 200 m.
		PhysicsRopeSettings MakeSettings(float length)
		{
			PhysicsRopeSettings settings;
			settings.Length = length;
			settings.MinLength = 0.5f;
			settings.MaxLength = 200.0f;
			return settings;
		}

		// The times at which `values` (one per tick) crosses zero upward, linearly interpolated.
		std::vector<double> FindUpwardCrossings(const std::vector<float>& values)
		{
			std::vector<double> crossings;
			for (size_t tick = 1; tick < values.size(); ++tick)
			{
				if (values[tick - 1] < 0.0f && values[tick] >= 0.0f)
				{
					const double fraction = values[tick - 1] / static_cast<double>(values[tick - 1] - values[tick]);
					crossings.push_back((static_cast<double>(tick - 1) + fraction) * FixedDelta);
				}
			}
			return crossings;
		}

		// A point drawn x, then y, then z, each in [low, high) of its axis.
		glm::vec3 DrawPoint(Random& random, const glm::vec3& low, const glm::vec3& high)
		{
			const float x = static_cast<float>(random.RangeDouble(low.x, high.x));
			const float y = static_cast<float>(random.RangeDouble(low.y, high.y));
			const float z = static_cast<float>(random.RangeDouble(low.z, high.z));
			return glm::vec3(x, y, z);
		}

		float GetDistance(const glm::vec3& a, const glm::vec3& b)
		{
			return glm::length(a - b);
		}

	}

	TEST_SUITE("Physics")
	{
		TEST_CASE("PhysicsWorldRopes: a 60 m line under a 2,250 kg body swings a 300 kg load at the pendulum's period")
		{
			// The top body is free horizontally (its vertical motion and rotation locked, which holds its weight and the load's):
			// the two-body pendulum's period 2 pi sqrt(L M / (g (M + m))), 6.1 % under the simple 2 pi sqrt(L / g).
			constexpr float Top = 2250.0f;
			constexpr float Load = 300.0f;
			constexpr float Length = 60.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Dynamic, Top, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f) },
				PhysicsDofs::TranslationX | PhysicsDofs::TranslationZ);
			// Swung 3 m sideways at the line's length (attaching never yanks: a farther load would lengthen it); its weight then
			// stretches the line by T L / EA.
			const BodyHandle load = CreateBody(*world, glm::vec3(3.0f, 100.0f - std::sqrt(Length * Length - 9.0f), 0.0f), PhysicsMotionType::Dynamic, Load);
			const RopeHandle rope = CreateRope(*world, MakeRope(top, load, MakeSettings(Length)));
			CHECK(world->GetRopeState(rope).Length == doctest::Approx(Length));
			const float stretched = Length * (1.0f + Load * Gravity / 1.0e6f);

			std::vector<float> offsets;
			for (uint32_t tick = 0; tick < 1200; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				offsets.push_back(world->GetPose(load).Position.x - world->GetPose(top).Position.x);
			}
			std::vector<float> negated(offsets.size());
			std::transform(offsets.begin(), offsets.end(), negated.begin(), [](float value)
			{
				return -value;
			});
			const std::vector<double> downward = FindUpwardCrossings(negated);
			const std::vector<double> upward = FindUpwardCrossings(offsets);
			REQUIRE(downward.size() >= 1);
			REQUIRE(upward.size() >= 1);
			// From the first downward crossing (a quarter period in) to the next, and from the upward one to its successor or
			// twice the half period between them.
			const double half = upward.front() - downward.front();
			REQUIRE(half > 0.0);
			const double period = 2.0 * half;
			const double expected = 2.0 * std::numbers::pi * std::sqrt(static_cast<double>(stretched) * Top / (Gravity * (Top + Load)));
			CHECK(period == doctest::Approx(expected).epsilon(0.02));
			// The top swings against the load: the system's centre of mass stays (no horizontal force acts on it).
			const float centre = (Top * world->GetPose(top).Position.x + Load * world->GetPose(load).Position.x) / (Top + Load);
			CHECK(centre == doctest::Approx(Load * 3.0f / (Top + Load)).epsilon(0.05));
		}

		TEST_CASE("PhysicsWorldRopes: a loaded cable stretches by T L / EA")
		{
			for (const float load : { 300.0f, 700.0f })
			{
				CAPTURE(load);
				constexpr float Length = 90.0f;
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 100.0f - Length, 0.0f), PhysicsMotionType::Dynamic, load);
				PhysicsRopeSettings settings = MakeSettings(Length);
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
				StepWorld(*world, 900);

				const PhysicsRopeState state = world->GetRopeState(rope);
				CHECK(state.Tension == doctest::Approx(load * Gravity).epsilon(0.02));
				const float stretch = GetDistance(world->GetPose(top).Position, world->GetPose(hung).Position) - Length;
				CHECK(stretch == doctest::Approx(state.Tension * Length / settings.Stiffness).epsilon(0.02));
				CHECK(state.PathLength == doctest::Approx(Length + stretch).epsilon(1.0e-4));
			}
		}

		TEST_CASE("PhysicsWorldRopes: the winch reels at its speed under load with no step in position")
		{
			constexpr float Load = 300.0f;
			for (const float speed : { 0.5f, 1.0f, 2.0f })
			{
				CAPTURE(speed);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 100.0f - 40.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
				PhysicsRopeSettings settings = MakeSettings(40.0f);
				const RopeHandle rope = CreateRope(*world, MakeRope(top, load, settings));
				StepWorld(*world, 120);

				settings.WinchSpeed = -speed;
				REQUIRE(world->SetRopeSettings(rope, settings).has_value());
				const uint32_t ramp = static_cast<uint32_t>(std::ceil(speed / settings.WinchAcceleration / FixedDelta));
				float last = world->GetPose(load).Position.y;
				std::optional<float> lastMove;
				float largestJerk = 0.0f;
				float speedSum = 0.0f;
				float tensionSum = 0.0f;
				uint32_t samples = 0;
				for (uint32_t tick = 0; tick < ramp + 360; ++tick)
				{
					REQUIRE(world->StepRopeWinch(rope, FixedDelta).has_value());
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const float y = world->GetPose(load).Position.y;
					const float move = y - last;
					if (lastMove.has_value())
						largestJerk = std::max(largestJerk, std::abs(move - *lastMove));
					lastMove = move;
					last = y;
					if (tick >= ramp + 180)
					{
						speedSum += world->GetLinearVelocity(load).y;
						tensionSum += world->GetRopeState(rope).Tension;
						++samples;
					}
				}
				CHECK(world->GetRopeState(rope).WinchSpeed == doctest::Approx(-speed));
				CHECK(speedSum / static_cast<float>(samples) == doctest::Approx(speed).epsilon(0.05));
				// At a steady speed the load path carries the load's weight (the cable's own is the cable's).
				CHECK(tensionSum / static_cast<float>(samples) == doctest::Approx(Load * Gravity).epsilon(0.05));
				// No step: the tick's move never changes by more than the winch's move in a tick.
				CHECK(largestJerk <= speed * FixedDelta);
			}
		}

		TEST_CASE("PhysicsWorldRopes: winching never adds energy")
		{
			constexpr float Load = 300.0f;
			constexpr float Length = 30.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 100.0f - Length, 0.0f), PhysicsMotionType::Dynamic, Load);
			// The load path's energy alone: the lightest cable, whose own weight (the cable's, half of it on each end) does no
			// measurable work.
			PhysicsRopeSettings settings = MakeSettings(Length);
			settings.MassPerMetre = MinRopeMassPerMetre;
			const RopeHandle rope = CreateRope(*world, MakeRope(top, load, settings));
			StepWorld(*world, 300);

			// The load's mechanical energy (kinetic, potential and the span's elastic energy) less the winch's work.
			const auto energy = [&world, load, rope, &settings]()
			{
				const glm::vec3 velocity = world->GetLinearVelocity(load);
				const float y = world->GetPose(load).Position.y;
				const PhysicsRopeState state = world->GetRopeState(rope);
				const double stretch = std::max(0.0, static_cast<double>(state.PathLength) - state.Length);
				const double spring = 0.5 * settings.Stiffness / state.Length * stretch * stretch;
				return 0.5 * Load * glm::dot(velocity, velocity) + static_cast<double>(Load) * Gravity * y + spring;
			};
			// The winch's work: the drum moves stretched cable, (1 + T / EA) metres of it for each metre of material; the material
			// it winds in takes its strain energy (T^2 / 2 EA a metre) onto the drum, and what it pays out brings it back.
			double work = 0.0;
			double drum = 0.0;
			double lowest = energy();
			const double tolerance = 0.001 * Load * Gravity * Length;
			for (uint32_t tick = 0; tick < 1200; ++tick)
			{
				// Reeling in at 2 m/s, then out, then in again.
				settings.WinchSpeed = tick < 400 ? -2.0f : (tick < 800 ? 2.0f : -1.0f);
				REQUIRE(world->SetRopeSettings(rope, settings).has_value());
				const float before = world->GetRopeState(rope).Length;
				const Result<float> after = world->StepRopeWinch(rope, FixedDelta);
				REQUIRE(after.has_value());
				settings.Length = *after;
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const double tension = world->GetRopeState(rope).Tension;
				work += tension * (1.0 + tension / settings.Stiffness) * (before - *after);
				drum += 0.5 * tension * tension / settings.Stiffness * (before - *after);
				const double balance = energy() + drum - work;
				CHECK(balance <= lowest + tolerance);
				lowest = std::min(lowest, balance);
			}
		}

		TEST_CASE("PhysicsWorldRopes: a 10 kg hook under a 2,250 kg body holds its length")
		{
			constexpr float Top = 2250.0f;
			constexpr float Hook = 10.0f;
			constexpr float Length = 20.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Dynamic, Top, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f) },
				PhysicsDofs::TranslationX | PhysicsDofs::TranslationY | PhysicsDofs::TranslationZ);
			const BodyHandle hook = CreateBody(*world, glm::vec3(0.0f, 100.0f - Length, 0.0f), PhysicsMotionType::Dynamic, Hook);
			const PhysicsRopeSettings settings = MakeSettings(Length);
			const RopeHandle rope = CreateRope(*world, MakeRope(top, hook, settings));
			const float cable = settings.MassPerMetre * Length;
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				// A hover holding all of it, and a drift sideways back and forth for the middle half.
				const float side = tick >= 150 && tick < 450 ? 3000.0f * DetMath::Sin(static_cast<float>(tick) * 0.05f) : 0.0f;
				world->AddForce(top, glm::vec3(side, (Top + Hook + cable) * Gravity, 0.0f));
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const float distance = GetDistance(world->GetPose(top).Position, world->GetPose(hook).Position);
				CHECK(std::abs(distance - Length) <= 0.01f);
			}
			CHECK(world->GetRopeState(rope).Tension == doctest::Approx(Hook * Gravity).epsilon(0.25));
		}

		TEST_CASE("PhysicsWorldRopes: a rope breaks at its connected end above its BreakForce and holds below it")
		{
			constexpr float Load = 300.0f;
			for (const bool breaks : { false, true })
			{
				CAPTURE(breaks);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const float hang = 20.0f;
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 100.0f - hang, 0.0f), PhysicsMotionType::Dynamic, Load);
				PhysicsRopeSettings settings = MakeSettings(20.0f);
				// Hung at the rope's length, the load drops onto its stretch: up to twice its weight at first.
				settings.BreakForce = (breaks ? 0.8f : 2.5f) * Load * Gravity;
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
				uint32_t breakCount = 0;
				for (uint32_t tick = 0; tick < 300; ++tick)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const PhysicsRopeState state = world->GetRopeState(rope);
					if (state.Broke)
					{
						++breakCount;
						CHECK(state.BreakTension > settings.BreakForce);
						CHECK_FALSE(state.Attached);
					}
				}
				const PhysicsRopeState state = world->GetRopeState(rope);
				CHECK(breakCount == (breaks ? 1u : 0u));
				CHECK(state.Attached == !breaks);
				CHECK(world->IsRopeValid(rope));
				if (breaks)
				{
					// The load fell away; the cable hangs from its start, its free end below it.
					CHECK(world->GetPose(hung).Position.y < 100.0f - hang - 10.0f);
					const std::vector<glm::vec3> points = world->GetRopePoints(rope);
					const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
					const glm::vec3 first = glm::vec3(anchor + glm::dvec3(points.front()));
					const glm::vec3 last = glm::vec3(anchor + glm::dvec3(points.back()));
					CHECK(GetDistance(first, glm::vec3(0.0f, 100.0f, 0.0f)) < 1.0e-3f);
					CHECK(last.y < first.y - 15.0f);
					CHECK(state.Tension == 0.0f);
				}
			}
		}

		TEST_CASE("PhysicsWorldRopes: reeling in stalls while the tension exceeds WinchMaxForce")
		{
			constexpr float Load = 300.0f;
			for (const bool stalls : { true, false })
			{
				CAPTURE(stalls);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 100.0f - 20.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
				PhysicsRopeSettings settings = MakeSettings(20.0f);
				settings.WinchSpeed = -1.0f;
				// Above the start's tension when it reels in at the ramp's 2 m/s^2 (m (g + a)), or below its weight.
				settings.WinchMaxForce = (stalls ? 0.8f : 1.5f) * Load * Gravity;
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
				StepWorld(*world, 120);
				for (uint32_t tick = 0; tick < 240; ++tick)
				{
					REQUIRE(world->StepRopeWinch(rope, FixedDelta).has_value());
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				const PhysicsRopeState state = world->GetRopeState(rope);
				if (stalls)
				{
					CHECK(state.Length == doctest::Approx(20.0f));
					CHECK(state.WinchSpeed == 0.0f);
				}
				else
				{
					CHECK(state.Length < 17.0f);
					CHECK(state.WinchSpeed == doctest::Approx(-1.0f));
				}
			}
		}

		TEST_CASE("PhysicsWorldRopes: a free end hangs from its start")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(2.0f, 50.0f, -3.0f), PhysicsMotionType::Static);
			// Heavy drag, so its swing settles.
			PhysicsRopeSettings settings = MakeSettings(12.0f);
			settings.DragCoefficient = MaxRopeDragCoefficient;
			PhysicsRopeDescription description = MakeRope(top, BodyHandle(), settings);
			description.End.Attached = false;
			// Formed sideways, so it swings down to hang.
			for (uint32_t point = 0; point <= 24; ++point)
				description.Points.push_back(glm::dvec3(2.0 + 0.5 * point, 50.0, -3.0));
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 1800);

			const PhysicsRopeState state = world->GetRopeState(rope);
			CHECK_FALSE(state.Attached);
			CHECK(state.Tension == 0.0f);
			const std::vector<glm::vec3> points = world->GetRopePoints(rope);
			const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
			const glm::vec3 last = glm::vec3(anchor + glm::dvec3(points.back()));
			CHECK(std::abs(last.x - 2.0f) < 0.5f);
			CHECK(std::abs(last.z + 3.0f) < 0.5f);
			CHECK(last.y == doctest::Approx(50.0f - 12.0f).epsilon(0.01));
			CHECK(state.End.Position.y == doctest::Approx(last.y));
		}

		TEST_CASE("PhysicsWorldRopes: a cable at rest sleeps and wakes with an end, the air or a setting")
		{
			// A load hung from a static beam: once it and the cable are still, both sleep.
			constexpr float Load = 20.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 50.0f - 8.0f, 0.0f), PhysicsMotionType::Dynamic, Load, SphereShapeGeometry{ .Radius = 0.25f },
				PhysicsDofs::All, true);
			PhysicsRopeSettings settings = MakeSettings(8.0f);
			const RopeHandle rope = CreateRope(*world, MakeRope(top, load, settings));
			const auto settle = [&world, rope, load]()
			{
				for (uint32_t tick = 0; tick < 1200 && !world->GetRopeState(rope).Sleeping; ++tick)
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				const std::vector<glm::vec3> points = world->GetRopePoints(rope);
				const std::vector<glm::vec3> previous = world->GetRopePreviousPoints(rope);
				float fastest = 0.0f;
				for (size_t point = 0; point < std::min(points.size(), previous.size()); ++point)
					fastest = std::max(fastest, glm::length(points[point] - previous[point]) / FixedDelta);
				INFO("the cable's fastest point ", fastest, " m/s; the load asleep: ", world->IsSleeping(load));
				CHECK(world->GetRopeState(rope).Sleeping);
				return world->GetRopeState(rope).Sleeping;
			};
			REQUIRE(settle());
			CHECK(world->IsSleeping(load));

			// The air.
			std::vector<glm::vec3> air(world->GetRopePoints(rope).size(), glm::vec3(5.0f, 0.0f, 0.0f));
			REQUIRE(world->SetRopeAir(rope, air).has_value());
			StepWorld(*world, 1);
			CHECK_FALSE(world->GetRopeState(rope).Sleeping);
			std::fill(air.begin(), air.end(), glm::vec3(0.0f));
			REQUIRE(world->SetRopeAir(rope, air).has_value());
			REQUIRE(settle());
			// The same air again changes nothing.
			REQUIRE(world->SetRopeAir(rope, air).has_value());
			StepWorld(*world, 1);
			CHECK(world->GetRopeState(rope).Sleeping);

			// A setting.
			settings.DragCoefficient = 2.0f;
			REQUIRE(world->SetRopeSettings(rope, settings).has_value());
			CHECK_FALSE(world->GetRopeState(rope).Sleeping);
			REQUIRE(settle());

			// An end: the load pushed.
			const glm::vec3 before = world->GetRopePoints(rope).back();
			world->AddImpulse(load, glm::vec3(Load * 2.0f, 0.0f, 0.0f));
			StepWorld(*world, 2);
			CHECK_FALSE(world->GetRopeState(rope).Sleeping);
			CHECK(world->GetRopePoints(rope).back().x > before.x + 0.03f);
		}

		TEST_CASE("PhysicsWorldRopes: the cable's drag pulls each point toward its air")
		{
			// A free cable hanging in a uniform 10 m/s horizontal air leans at the angle where the drag across it balances its
			// weight's part across it: q d U^2 cos^2 theta = w sin theta (cross-flow drag; a straight line, its tension growing
			// up from the free end).
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Static);
			const PhysicsRopeSettings settings = MakeSettings(10.0f);
			PhysicsRopeDescription description = MakeRope(top, BodyHandle(), settings);
			description.End.Attached = false;
			const RopeHandle rope = CreateRope(*world, description);
			for (uint32_t tick = 0; tick < 900; ++tick)
			{
				const std::vector<glm::vec3> air(world->GetRopePoints(rope).size(), glm::vec3(10.0f, 0.0f, 0.0f));
				REQUIRE(world->SetRopeAir(rope, air).has_value());
				REQUIRE(world->Step(FixedDelta, 1).has_value());
			}
			const std::vector<glm::vec3> points = world->GetRopePoints(rope);
			const glm::vec3 lean = points.back() - points.front();
			const double angle = DetMath::ATan2(static_cast<double>(lean.x), static_cast<double>(-lean.y));
			const double drag = 0.5 * RopeAirDensity * settings.DragCoefficient * 2.0 * settings.Radius * 100.0;
			const double weight = settings.MassPerMetre * Gravity;
			// drag (1 - s^2) = weight s, s = sin theta.
			const double sine = (-weight + std::sqrt(weight * weight + 4.0 * drag * drag)) / (2.0 * drag);
			const double expected = DetMath::ASin(sine);
			CHECK(angle == doctest::Approx(expected).epsilon(0.02));

			// A swing is slower with more drag: a cable released sideways swings down, its free end's fastest speed lower.
			const auto swing = [](float coefficient)
			{
				Scope<PhysicsWorld> still = CreateWorld();
				const BodyHandle hold = CreateBody(*still, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Static);
				PhysicsRopeSettings swingSettings = MakeSettings(10.0f);
				swingSettings.DragCoefficient = coefficient;
				PhysicsRopeDescription swinging = MakeRope(hold, BodyHandle(), swingSettings);
				swinging.End.Attached = false;
				for (uint32_t point = 0; point <= 20; ++point)
					swinging.Points.push_back(glm::dvec3(0.5 * point, 50.0, 0.0));
				const RopeHandle swung = CreateRope(*still, swinging);
				float fastest = 0.0f;
				for (uint32_t tick = 0; tick < 120; ++tick)
				{
					StepWorld(*still, 1);
					fastest = std::max(fastest, glm::length(still->GetRopeState(swung).End.Velocity));
				}
				return fastest;
			};
			CHECK(swing(10.0f) < 0.7f * swing(0.0f));
			CHECK(swing(2.0f) < swing(0.0f));
		}

		TEST_CASE("PhysicsWorldRopes: destroying a body frees its ropes' ends, and the world removes ropes before bodies")
		{
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Dynamic, 50.0f);
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 40.0f, 0.0f), PhysicsMotionType::Dynamic, 5.0f);
				const BodyHandle other = CreateBody(*world, glm::vec3(5.0f, 50.0f, 0.0f), PhysicsMotionType::Static);
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, MakeSettings(10.0f)));
				StepWorld(*world, 10);

				world->DestroyBody(hung);
				CHECK(world->IsRopeValid(rope));
				CHECK_FALSE(world->GetRopeState(rope).Attached);
				StepWorld(*world, 10);
				CHECK(world->GetRopeState(rope).Tension == 0.0f);

				// The start's body: the cable is kept, waiting for its new start.
				world->DestroyBody(top);
				CHECK(world->IsRopeValid(rope));
				StepWorld(*world, 10);
				const std::vector<glm::vec3> points = world->GetRopePoints(rope);
				REQUIRE(points.size() >= 2);
				REQUIRE(world->SetRopeStart(rope, other, glm::vec3(0.0f)).has_value());
				StepWorld(*world, 10);
				const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
				CHECK(GetDistance(glm::vec3(anchor + glm::dvec3(world->GetRopePoints(rope).front())), glm::vec3(5.0f, 50.0f, 0.0f)) < 1.0e-3f);
			}
			{
				// A world destroyed with ropes between live bodies removes them first (Jolt holds their bodies' pointers).
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle a = CreateBody(*world, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Dynamic, 50.0f);
				const BodyHandle b = CreateBody(*world, glm::vec3(0.0f, 40.0f, 0.0f), PhysicsMotionType::Dynamic, 5.0f);
				CreateRope(*world, MakeRope(a, b, MakeSettings(10.0f)));
				CreateRope(*world, MakeRope(b, BodyHandle(), MakeSettings(10.0f), glm::vec3(3.0f, 45.0f, 0.0f)));
				StepWorld(*world, 5);
				CHECK(world->GetRopeCount() == 2u);
				world.reset();
			}
		}

		TEST_CASE("PhysicsWorldRopes: random ropes and edits never reach a Jolt assert")
		{
			// Valid and invalid ropes, settings, ends, air and body edits in a seeded mix, stepped under Jolt's asserts and (in
			// Debug) its floating-point traps: every refusal is an error, every state finite.
			Random random(0x70A1u);
			Scope<PhysicsWorld> world = CreateWorld();
			std::vector<BodyHandle> bodies;
			std::vector<RopeHandle> ropes;
			const auto pick = [&random](auto& values)
			{
				return values[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(values.size()) - 1))];
			};
			const auto randomSettings = [&random]()
			{
				PhysicsRopeSettings settings;
				settings.MinLength = static_cast<float>(random.RangeDouble(0.0, 5.0));
				settings.MaxLength = static_cast<float>(random.RangeDouble(1.0, 60.0));
				settings.Length = static_cast<float>(random.RangeDouble(0.0, 70.0));
				settings.WinchSpeed = static_cast<float>(random.RangeDouble(-25.0, 25.0));
				settings.WinchAcceleration = static_cast<float>(random.RangeDouble(0.0, 50.0));
				settings.WinchMaxForce = static_cast<float>(random.RangeDouble(0.0, 5000.0));
				settings.MassPerMetre = static_cast<float>(random.RangeDouble(0.0005, 5.0));
				settings.Stiffness = static_cast<float>(random.NextBool(0.1) ? 1.0e10 : random.RangeDouble(0.5, 1.0e8));
				settings.Damping = static_cast<float>(random.RangeDouble(0.0, 11.0));
				settings.BendStiffness = static_cast<float>(random.RangeDouble(0.0, 1.1));
				settings.Radius = static_cast<float>(random.RangeDouble(0.0005, 0.3));
				settings.SegmentLength = static_cast<float>(random.RangeDouble(0.03, 3.0));
				settings.DragCoefficient = static_cast<float>(random.RangeDouble(0.0, 11.0));
				settings.BreakForce = static_cast<float>(random.NextBool(0.3) ? random.RangeDouble(0.0, 3000.0) : 0.0);
				settings.CollideConnected = random.NextBool();
				settings.VelocitySteps = static_cast<uint32_t>(random.RangeInt(0, 300));
				return settings;
			};
			for (uint32_t round = 0; round < 400; ++round)
			{
				const int64_t action = random.RangeInt(0, 11);
				if (action == 0 || bodies.size() < 3)
				{
					const auto type = static_cast<PhysicsMotionType>(random.RangeInt(0, 2));
					const glm::vec3 position = DrawPoint(random, glm::vec3(-20.0f, 0.0f, -20.0f), glm::vec3(20.0f, 40.0f, 20.0f));
					const float mass = static_cast<float>(random.RangeDouble(0.5, 3000.0));
					bodies.push_back(CreateBody(*world, position, type, mass));
				}
				else if (action <= 2)
				{
					PhysicsRopeDescription description;
					description.Body = pick(bodies);
					description.End.Attached = random.NextBool(0.8);
					description.End.ConnectedBody = random.NextBool(0.7) ? pick(bodies) : BodyHandle();
					description.End.ConnectedAnchor = DrawPoint(random, glm::vec3(-30.0f, 0.0f, -30.0f), glm::vec3(30.0f, 50.0f, 30.0f));
					description.Anchor = DrawPoint(random, glm::vec3(-1.0f), glm::vec3(1.0f));
					description.Settings = randomSettings();
					description.Priority = random.NextU32();
					Result<RopeHandle> rope = world->CreateRope(description);
					if (rope.has_value())
						ropes.push_back(*rope);
				}
				else if (action == 3 && !ropes.empty())
					static_cast<void>(world->SetRopeSettings(pick(ropes), randomSettings()));
				else if (action == 4 && !ropes.empty())
				{
					const PhysicsRopeEndDescription end{ .ConnectedBody = random.NextBool() ? pick(bodies) : BodyHandle(),
						.ConnectedAnchor = DrawPoint(random, glm::vec3(-10.0f, 0.0f, 0.0f), glm::vec3(10.0f, 50.0f, 0.0f)),
						.Attached = random.NextBool(0.7) };
					static_cast<void>(world->SetRopeEnd(pick(ropes), end));
				}
				else if (action == 5 && !ropes.empty())
					static_cast<void>(world->StepRopeWinch(pick(ropes), FixedDelta));
				else if (action == 6 && !ropes.empty())
				{
					const RopeHandle rope = pick(ropes);
					std::vector<glm::vec3> air(world->GetRopePoints(rope).size() + (random.NextBool(0.2) ? 1 : 0),
						DrawPoint(random, glm::vec3(-30.0f, -5.0f, -30.0f), glm::vec3(30.0f, 5.0f, 30.0f)));
					static_cast<void>(world->SetRopeAir(rope, air));
				}
				else if (action == 7 && bodies.size() > 3)
				{
					const size_t index = static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(bodies.size()) - 1));
					world->DestroyBody(bodies[index]);
					bodies.erase(bodies.begin() + static_cast<std::ptrdiff_t>(index));
				}
				else if (action == 8 && !ropes.empty())
				{
					const RopeHandle rope = pick(ropes);
					if (random.NextBool(0.3))
					{
						world->DestroyRope(rope);
						std::erase(ropes, rope);
					}
					else
						static_cast<void>(world->SetRopeStart(rope, pick(bodies), glm::vec3(0.0f)));
				}
				else if (action == 9)
				{
					const BodyHandle body = pick(bodies);
					world->SetPose(body, PhysicsPose{ .Position = DrawPoint(random, glm::vec3(-20.0f, 0.0f, 0.0f), glm::vec3(20.0f, 40.0f, 0.0f)) }, true);
				}
				else if (action == 10)
				{
					const BodyHandle body = pick(bodies);
					if (world->GetMotionType(body) == PhysicsMotionType::Dynamic)
						static_cast<void>(world->SetBodyMass(body, static_cast<float>(random.RangeDouble(-1.0, 5000.0)), PhysicsMassOverride{}));
				}
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				for (const RopeHandle rope : ropes)
				{
					const PhysicsRopeState state = world->GetRopeState(rope);
					REQUIRE(std::isfinite(state.Tension));
					REQUIRE(std::isfinite(state.PathLength));
					for (const glm::vec3& point : world->GetRopePoints(rope))
						REQUIRE((std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z)));
				}
			}
		}

		TEST_CASE("PhysicsWorldRopes: ropes given the same priorities step identically whatever order they were created in")
		{
			const auto run = [](bool reversed)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 30.0f, 0.0f), PhysicsMotionType::Dynamic, 500.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f) });
				const BodyHandle left = CreateBody(*world, glm::vec3(-3.0f, 20.0f, 0.0f), PhysicsMotionType::Dynamic, 40.0f);
				const BodyHandle right = CreateBody(*world, glm::vec3(4.0f, 22.0f, 1.0f), PhysicsMotionType::Dynamic, 70.0f);
				PhysicsRopeDescription first = MakeRope(top, left, MakeSettings(11.0f));
				first.Priority = 7;
				PhysicsRopeDescription second = MakeRope(top, right, MakeSettings(9.0f));
				second.Anchor = glm::vec3(0.5f, -1.0f, 0.0f);
				second.Priority = 3;
				RopeHandle a;
				RopeHandle b;
				if (reversed)
				{
					b = CreateRope(*world, second);
					a = CreateRope(*world, first);
				}
				else
				{
					a = CreateRope(*world, first);
					b = CreateRope(*world, second);
				}
				for (uint32_t tick = 0; tick < 300; ++tick)
				{
					world->AddForce(top, glm::vec3(0.0f, 600.0f * Gravity, 0.0f));
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				std::vector<std::byte> bytes;
				world->AppendRopeState(a, bytes);
				world->AppendRopeState(b, bytes);
				for (const BodyHandle body : { top, left, right })
				{
					const PhysicsPose pose = world->GetPose(body);
					for (const float value : { pose.Position.x, pose.Position.y, pose.Position.z, pose.Rotation.x, pose.Rotation.w })
					{
						const auto bits = std::bit_cast<std::array<std::byte, 4>>(value);
						bytes.insert(bytes.end(), bits.begin(), bits.end());
					}
				}
				return bytes;
			};
			const std::vector<std::byte> forward = run(false);
			const std::vector<std::byte> backward = run(true);
			CHECK(forward.size() > 100u);
			CHECK(forward == backward);
		}

		TEST_CASE("PhysicsWorldRopes: a rope between kinematic ends at (24,576, 50, 24,576) swings, sags and slides as at home")
		{
			// The same rope between kinematic ends at home and at the map's corner (each end exact in float at both), started
			// sideways so it swings and sags, its start drifting up at 0.05 m/s: its points relative to its anchor stay within
			// 0.1 mm of home's. World-space float points at the corner (a 2 mm step) would freeze its slow motion there.
			const auto run = [](const glm::vec3& offset)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle start = CreateBody(*world, offset + glm::vec3(-5.0f, 50.0f, 0.0f), PhysicsMotionType::Kinematic);
				const BodyHandle end = CreateBody(*world, offset + glm::vec3(5.0f, 50.0f, 0.0f), PhysicsMotionType::Kinematic);
				PhysicsRopeDescription description = MakeRope(start, end, MakeSettings(12.0f));
				// A shape sideways from the line between the ends.
				for (uint32_t point = 0; point <= 24; ++point)
				{
					const double along = -5.0 + 10.0 * point / 24.0;
					const double out = 2.0 * DetMath::Sin(std::numbers::pi * point / 24.0);
					description.Points.push_back(glm::dvec3(offset) + glm::dvec3(along, 50.0, out));
				}
				const RopeHandle rope = CreateRope(*world, description);
				std::vector<std::vector<glm::vec3>> frames;
				for (uint32_t tick = 0; tick < 600; ++tick)
				{
					const float rise = 0.05f * static_cast<float>(tick + 1) * FixedDelta;
					world->MoveKinematic(start, PhysicsPose{ .Position = offset + glm::vec3(-5.0f, 50.0f + rise, 0.0f) }, FixedDelta);
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					frames.push_back(world->GetRopePoints(rope));
				}
				CHECK(world->GetRopeCableAnchor(rope) == glm::dvec3(offset.x, 0.0, offset.z));
				return frames;
			};
			const std::vector<std::vector<glm::vec3>> home = run(glm::vec3(0.0f));
			const std::vector<std::vector<glm::vec3>> corner = run(glm::vec3(24576.0f, 0.0f, 24576.0f));
			REQUIRE(home.size() == corner.size());
			float largest = 0.0f;
			float travel = 0.0f;
			for (size_t frame = 0; frame < home.size(); ++frame)
			{
				REQUIRE(home[frame].size() == corner[frame].size());
				for (size_t point = 0; point < home[frame].size(); ++point)
					largest = std::max(largest, GetDistance(home[frame][point], corner[frame][point]));
			}
			for (size_t point = 0; point < home.front().size(); ++point)
				travel = std::max(travel, GetDistance(home.front()[point], home.back()[point]));
			CHECK(largest <= 1.0e-4f);
			// It did move: it swung down from the side.
			CHECK(travel > 0.5f);
		}

		TEST_CASE("PhysicsWorldRopes: a start leaving its grid cell moves the cable anchor by whole steps and the cable steps on unchanged")
		{
			// A cable hanging from a kinematic start lifted from y = 40 past y = 256 (its anchor steps from 0 to 256 on y) against a
			// twin 128 m lower whose start never leaves its cell (its anchor stays 0), each start on exact float positions (a speed
			// ramped over 64 ticks to 1/4 m a tick): their world points stay within a float step at 512 m of each other.
			const auto run = [](float offset, glm::dvec3& anchor)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle start = CreateBody(*world, glm::vec3(0.0f, offset + 40.0f, 0.0f), PhysicsMotionType::Kinematic);
				PhysicsRopeDescription description = MakeRope(start, BodyHandle(), MakeSettings(6.0f));
				description.End.Attached = false;
				const RopeHandle rope = CreateRope(*world, description);
				float lifted = 0.0f;
				for (uint32_t tick = 0; lifted < 220.0f; ++tick)
				{
					lifted += static_cast<float>(std::min(tick + 1, 64u)) / 256.0f;
					world->MoveKinematic(start, PhysicsPose{ .Position = glm::vec3(0.0f, offset + 40.0f + lifted, 0.0f) }, FixedDelta);
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				anchor = world->GetRopeCableAnchor(rope);
				std::vector<glm::dvec3> points;
				for (const glm::vec3& point : world->GetRopePoints(rope))
					points.push_back(anchor + glm::dvec3(point));
				return points;
			};
			glm::dvec3 movedAnchor(0.0);
			glm::dvec3 twinAnchor(0.0);
			const std::vector<glm::dvec3> moved = run(0.0f, movedAnchor);
			const std::vector<glm::dvec3> twin = run(-128.0f, twinAnchor);
			CHECK(movedAnchor == glm::dvec3(0.0, 256.0, 0.0));
			CHECK(twinAnchor == glm::dvec3(0.0));
			REQUIRE(moved.size() == twin.size());
			const double step = 512.0 * 0x1.0p-23;
			double largest = 0.0;
			for (size_t point = 0; point < moved.size(); ++point)
			{
				largest = std::max(largest, std::abs(moved[point].x - twin[point].x));
				largest = std::max(largest, std::abs(moved[point].y - 128.0 - twin[point].y));
				largest = std::max(largest, std::abs(moved[point].z - twin[point].z));
			}
			CAPTURE(largest);
			CHECK(largest <= step);
		}

		TEST_CASE("PhysicsWorld: SetBodyMass changes a Dynamic body's mass in place, keeping its handle, contacts, joints and ropes")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle ground = CreateBody(*world, glm::vec3(0.0f, -1.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(20.0f, 1.0f, 20.0f) });
			const BodyHandle box = CreateBody(*world, glm::vec3(0.0f, 0.5f, 0.0f), PhysicsMotionType::Dynamic, 100.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) });
			const BodyHandle post = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
			PhysicsJointDescription joint;
			joint.Type = PhysicsJointType::Distance;
			joint.Body = box;
			joint.ConnectedBody = post;
			joint.Settings.UpperLimit = 20.0f;
			const Result<JointHandle> jointHandle = world->CreateJoint(joint);
			REQUIRE(jointHandle.has_value());
			PhysicsRopeSettings settings = MakeSettings(12.0f);
			const RopeHandle rope = CreateRope(*world, MakeRope(post, box, settings));
			StepWorld(*world, 60);
			static_cast<void>(world->DrainContactEvents());

			REQUIRE(world->SetBodyMass(box, 700.0f, PhysicsMassOverride{}).has_value());
			CHECK(world->IsBodyValid(box));
			CHECK(world->IsJointValid(*jointHandle));
			CHECK(world->IsRopeValid(rope));
			CHECK(world->GetRopeState(rope).Attached);
			StepWorld(*world, 10);
			// Its contact with the ground persists: no contact begins again.
			for (const ContactEvent& contact : world->DrainContactEvents())
				CHECK(contact.Kind != ContactEventKind::Added);
			// An impulse moves it as 700 kg.
			world->SetLinearVelocity(box, glm::vec3(0.0f));
			const glm::vec3 before = world->GetLinearVelocity(box);
			world->AddImpulse(box, glm::vec3(0.0f, 0.0f, 700.0f));
			CHECK(world->GetLinearVelocity(box).z - before.z == doctest::Approx(1.0f));

			// A centre-of-mass offset moves the centre of mass, the body's origin where it was.
			const glm::vec3 origin = world->GetPose(box).Position;
			REQUIRE(world->SetBodyMass(box, 700.0f, PhysicsMassOverride{ .CenterOfMassOffset = glm::vec3(0.0f, 0.2f, 0.0f) }).has_value());
			CHECK(world->GetPose(box).Position == origin);
			CHECK(world->GetCenterOfMassPosition(box).y == doctest::Approx(origin.y + 0.2f).epsilon(1.0e-3));

			// Its refusals, with nothing changed.
			CHECK_FALSE(world->SetBodyMass(box, 0.0f, PhysicsMassOverride{}).has_value());
			CHECK_FALSE(world->SetBodyMass(box, 2.0f * MaxPhysicsMass, PhysicsMassOverride{}).has_value());
			CHECK_FALSE(world->SetBodyMass(box, 10.0f, PhysicsMassOverride{ .InertiaScale = glm::vec3(0.0f) }).has_value());
			CHECK_FALSE(world->SetBodyMass(ground, 10.0f, PhysicsMassOverride{}).has_value());
			CHECK_FALSE(world->SetBodyMass(BodyHandle(), 10.0f, PhysicsMassOverride{}).has_value());
			world->SetLinearVelocity(box, glm::vec3(0.0f));
			world->AddImpulse(box, glm::vec3(0.0f, 0.0f, 700.0f));
			CHECK(world->GetLinearVelocity(box).z == doctest::Approx(1.0f));
		}
	}

}
